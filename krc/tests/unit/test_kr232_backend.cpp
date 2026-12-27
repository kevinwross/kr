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

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "backend/kr232_backend.h"
#include "backend/kr232_cfg.h"
#include "backend/register_allocator.h"
#include "debug/debug_record_text.h"
#include "doctest.h"
#include "ir/ir.h"
#include "krc/target/target.h"
#include "krc/toolchain.h"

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

// The caller colours the raw allocator proposes, before the backend's fixed
// clobber filter decides which of them the emitter can honour.
std::unordered_map<const krc::ir::Value*, std::uint32_t>
proposed_caller_colours(const Function& function) {
    krc::backend::RegisterAllocation allocation;
    std::string error;
    REQUIRE_MESSAGE(krc::backend::allocate_registers(function, {2, 4, 5},
                                                     allocation, error),
                    error);
    return allocation.registers;
}

std::uint32_t frame_bytes_of(
    const Module& module, const Function& function,
    krc::backend::OptimizationLevel level =
        krc::backend::OptimizationLevel::O0) {
    const krc::backend::Kr232Backend backend(module, kr232_profile(), level);
    return backend.frame_bytes(function);
}

bool has_enter(std::string_view text, std::uint32_t bytes) {
    return text.find("enter #" + std::to_string(bytes) + ", #0") !=
           std::string_view::npos;
}

std::size_t count_occurrences(std::string_view text, std::string_view needle) {
    std::size_t count = 0;
    for (std::size_t at = text.find(needle); at != std::string_view::npos;
         at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

// True when some emitted line contains both needles. Used to assert an
// instruction shape without depending on the allocator's chosen register.
bool has_line_with(std::string_view text, std::string_view first,
                   std::string_view second) {
    std::istringstream stream{std::string(text)};
    std::string line;
    while (std::getline(stream, line)) {
        if (line.find(first) != std::string::npos &&
            line.find(second) != std::string::npos) {
            return true;
        }
    }
    return false;
}

// True when a load of `mnemonic` ends in the given displacement (for example
// "ldbu " and "+1]"). Frame accesses through r13 are excluded, so a "-4]"
// displacement cannot be satisfied by a parameter or local slot.
bool has_direct_load(std::string_view text, std::string_view mnemonic,
                     std::string_view suffix) {
    std::istringstream stream{std::string(text)};
    std::string line;
    while (std::getline(stream, line)) {
        if (line.find(mnemonic) == std::string::npos ||
            line.find("[r13") != std::string::npos) {
            continue;
        }
        if (line.size() >= suffix.size() &&
            line.compare(line.size() - suffix.size(), suffix.size(), suffix) == 0) {
            return true;
        }
    }
    return false;
}

// True when a conditional branch is immediately followed by an unconditional
// one, the `b<cond> target; bra other` shape that block layout removes when one
// successor becomes the fall-through.
bool has_conditional_then_bra(std::string_view text) {
    std::istringstream stream{std::string(text)};
    std::string line;
    bool previous_conditional = false;
    while (std::getline(stream, line)) {
        const auto start = line.find_first_not_of(" \t");
        if (start == std::string::npos) {
            continue;
        }
        const std::string trimmed = line.substr(start);
        if (trimmed.front() == '.' || trimmed.front() == ';' ||
            trimmed.back() == ':') {
            continue;
        }
        const auto space = trimmed.find_first_of(" \t");
        const std::string mnemonic =
            trimmed.substr(0, space == std::string::npos ? trimmed.size()
                                                         : space);
        if (mnemonic == "bra") {
            if (previous_conditional) {
                return true;
            }
            previous_conditional = false;
            continue;
        }
        previous_conditional =
            mnemonic.size() == 3 && mnemonic[0] == 'b' &&
            mnemonic != "b";
    }
    return false;
}

// True when `assembly` stores `home` to a frame slot before the call marker and
// reloads that same slot into `home` after it: the non-debug spill pair.
bool has_spill_pair(std::string_view assembly, std::string_view call,
                    std::string_view home) {
    const auto call_at = assembly.find(call);
    if (call_at == std::string_view::npos) {
        return false;
    }
    const std::string reload = "ld " + std::string(home) + ", [r13-";
    const auto load_at = assembly.find(reload, call_at);
    if (load_at == std::string_view::npos) {
        return false;
    }
    auto slot_start = load_at + reload.size();
    auto slot_end = slot_start;
    while (slot_end < assembly.size() && assembly[slot_end] >= '0' &&
           assembly[slot_end] <= '9') {
        ++slot_end;
    }
    const std::string slot(assembly.substr(slot_start, slot_end - slot_start));
    const std::string store = "st [r13-" + slot + "], " + std::string(home);
    return assembly.substr(0, call_at).find(store) != std::string_view::npos;
}

// The `N` of every `enter #N, #0` line, in emission order.
std::vector<std::uint32_t> emitted_enter_bytes(std::string_view assembly) {
    std::vector<std::uint32_t> frames;
    std::istringstream stream{std::string(assembly)};
    std::string line;
    while (std::getline(stream, line)) {
        const auto first = line.find_first_not_of(" \t");
        if (first == std::string::npos) {
            continue;
        }
        const auto rest = line.substr(first);
        if (rest.rfind("enter #", 0) != 0) {
            continue;
        }
        frames.push_back(static_cast<std::uint32_t>(
            std::stoul(rest.substr(std::string("enter #").size()))));
    }
    return frames;
}

// The frame named by each `.debug_function <display> <symbol> <frame> <type>`
// record, keyed by symbol.
std::map<std::string, std::uint32_t> debug_function_frames(
    std::string_view assembly) {
    std::map<std::string, std::uint32_t> frames;
    std::istringstream stream{std::string(assembly)};
    std::string line;
    while (std::getline(stream, line)) {
        std::istringstream fields{line};
        std::string directive;
        std::string display_name;
        std::string symbol;
        std::string frame;
        fields >> directive;
        if (directive != ".debug_function") {
            continue;
        }
        // The display name is one field, quoted when it contains a space.
        if (!krc::debug::read_debug_name(fields, display_name)) {
            continue;
        }
        fields >> symbol >> frame;
        if (symbol.empty() || frame.empty()) {
            continue;
        }
        frames.emplace(symbol, static_cast<std::uint32_t>(std::stoul(frame)));
    }
    return frames;
}

// The frame column of every `stats\t<name>\t<ins>\t<blocks>\t<frame>` row,
// including the TOTAL row.
std::map<std::string, std::uint32_t> stats_frames(std::string_view stats) {
    std::map<std::string, std::uint32_t> frames;
    std::istringstream stream{std::string(stats)};
    std::string line;
    while (std::getline(stream, line)) {
        std::istringstream fields{line};
        std::string tag;
        std::string name;
        std::string instructions;
        std::string blocks;
        std::string frame;
        fields >> tag >> name >> instructions >> blocks >> frame;
        if (tag != "stats" || name.empty() || frame.empty()) {
            continue;
        }
        frames.emplace(name, static_cast<std::uint32_t>(std::stoul(frame)));
    }
    return frames;
}

}  // namespace

// Each function gets its own `.text.<symbol>` section, so section GC can drop an
// unused function inside the translation unit without touching its neighbours.
TEST_CASE("KR232 emits each function in its own text section") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    IRBuilder builder(types);
    for (const auto& [name, value] :
         std::array<std::pair<const char*, int>, 2>{{{"first", 0}, {"second", 1}}}) {
        Function* function = module.add_function(
            name, types.function_type(i32, {}), Linkage::External);
        BasicBlock* entry = function->add_block("entry");
        builder.set_insert_point(entry);
        builder.create_ret(module.constant_int(i32, value));
    }
    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find(".text.first\n") != std::string::npos);
    CHECK(emitted.text.find(".text.second\n") != std::string::npos);
    // The base `.text` is not emitted when every function has its own section.
    CHECK(emitted.text.rfind(".text\n", 0) == std::string::npos);
    CHECK(emitted.text.find("\n.text\n") == std::string::npos);
}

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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
    CHECK(frame_bytes_of(module, *function) == 8u);
    // The variable's home is the value's slot at -8, not the removed -12.
    CHECK(emitted.text.find(".debug_var probe status -8 ") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status -12 ") == std::string::npos);
    // The value's own store writes the home once; the copy is suppressed.
    CHECK(count_occurrences(emitted.text, "st [r13-8], r") == 1u);
    CHECK(emitted.text.find("st [r13-12], r6") == std::string::npos);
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *probe, krc::backend::OptimizationLevel::O2)));
    CHECK(emitted.text.find(".debug_var probe status -4 ") != std::string::npos);
    CHECK(count_occurrences(emitted.text, "st [r13-4], r") == 1u);
    CHECK(emitted.text.find("call produce") != std::string::npos);
}

// A value that crosses two calls and is the base of two constant-offset stores
// earns enough direct-store credit to pay for a callee-saved colour, but two
// spill pairs would cost more than the colour, so the function saves and
// restores that register around its body.
TEST_CASE("KR232 allocates a cross-call direct store base to a callee-saved register") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {pointer}), Linkage::External);
    Function* barrier = module.add_function(
        "barrier", types.function_type(types.void_type(), {}), Linkage::External);
    barrier->declaration = true;
    auto* base = probe->add_parameter(pointer, "base");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* value = builder.create(krc::ir::Opcode::BitCast, pointer, {base}, "value");
    // Two calls make the spill pair cost 8 units, more than the 5-unit callee
    // save/restore/frame charge, so the long-range home stays.
    builder.create_call(barrier, {}, types.void_type(), "call");
    builder.create_call(barrier, {}, types.void_type(), "call2");
    auto* first = builder.create_gep(
        i32, value, {module.constant_int(i32, 0)}, false, "first");
    builder.create_store(module.constant_int(i32, 1), first);
    auto* second = builder.create_gep(
        i32, value, {module.constant_int(i32, 1)}, false, "second");
    builder.create_store(module.constant_int(i32, 2), second);
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const bool has_callee_saved_home =
        emitted.text.find("ld r8, [r13-") != std::string::npos ||
        emitted.text.find("ld r9, [r13-") != std::string::npos ||
        emitted.text.find("ld r10, [r13-") != std::string::npos ||
        emitted.text.find("ld r12, [r13-") != std::string::npos;
    CHECK(has_callee_saved_home);
}

// One call makes the spill pair (4 units) cheaper than the callee colour's
// 5-unit save/restore/frame charge: the same base takes a caller home, with a
// store before the call and a reload after it. The value is also the call's
// first argument, so the spill must happen after the argument is read and the
// reload after the result has been captured from R2.
TEST_CASE("KR232 spills a cross-call base that is also a call argument") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {pointer}), Linkage::External);
    Function* consume = module.add_function(
        "consume", types.function_type(types.void_type(), {pointer}),
        Linkage::External);
    consume->declaration = true;
    auto* base = probe->add_parameter(pointer, "base");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* value = builder.create(krc::ir::Opcode::BitCast, pointer, {base}, "value");
    builder.create_call(consume, {value}, types.void_type(), "call");
    auto* first = builder.create_gep(
        i32, value, {module.constant_int(i32, 0)}, false, "first");
    builder.create_store(module.constant_int(i32, 1), first);
    auto* second = builder.create_gep(
        i32, value, {module.constant_int(i32, 1)}, false, "second");
    builder.create_store(module.constant_int(i32, 2), second);
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(value);
    REQUIRE(colour != proposed.end());
    REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
    const std::string home = "r" + std::to_string(colour->second);
    CHECK(emitted.text.find("ld r8, [r13-") == std::string::npos);
    CHECK(emitted.text.find("ld r9, [r13-") == std::string::npos);
    CHECK(emitted.text.find("ld r10, [r13-") == std::string::npos);
    CHECK(emitted.text.find("ld r12, [r13-") == std::string::npos);
    CHECK(has_spill_pair(emitted.text, "call consume", home));
}

// A scalar call returns in R2 and is moved to R6 before its home is written.
// The spilled value's reload must come after that capture; a reload placed
// before it would turn the return value into the spilled value.
TEST_CASE("KR232 reloads a caller home after a scalar call result is captured") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    Function* produce = module.add_function(
        "produce", types.function_type(i32, {}), Linkage::External);
    produce->declaration = true;
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {pointer}), Linkage::External);
    auto* base = probe->add_parameter(pointer, "base");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* value = builder.create(krc::ir::Opcode::BitCast, pointer, {base}, "value");
    auto* result = builder.create_call(produce, {}, i32, "result");
    auto* first = builder.create_gep(
        i32, value, {module.constant_int(i32, 0)}, false, "first");
    builder.create_store(module.constant_int(i32, 1), first);
    auto* second = builder.create_gep(
        i32, value, {module.constant_int(i32, 1)}, false, "second");
    builder.create_store(module.constant_int(i32, 2), second);
    builder.create_ret(result);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(value);
    REQUIRE(colour != proposed.end());
    REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
    const std::string home = "r" + std::to_string(colour->second);
    const auto call = emitted.text.find("call produce");
    REQUIRE(call != std::string::npos);
    const auto capture = emitted.text.find("mov r6, r2", call);
    REQUIRE(capture != std::string::npos);
    const auto reload = emitted.text.find("ld " + home + ", [r13-", call);
    REQUIRE(reload != std::string::npos);
    CHECK(capture < reload);
    CHECK(has_spill_pair(emitted.text, "call produce", home));
}

// The indirect-call lowering has its own call site and result path; the spill
// store goes before the argument setup and the reload after the call, so a
// callee pointer in R7 and the argument registers are not disturbed.
TEST_CASE("KR232 spills a caller home around an indirect call") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    const TypePtr function_type =
        types.function_type(types.void_type(), {pointer});
    const TypePtr function_pointer = types.pointer_type(function_type);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {pointer, function_pointer}),
        Linkage::External);
    auto* base = probe->add_parameter(pointer, "base");
    auto* target = probe->add_parameter(function_pointer, "target");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* value = builder.create(krc::ir::Opcode::BitCast, pointer, {base}, "value");
    builder.create_call(target, {value}, types.void_type(), "call");
    auto* first = builder.create_gep(
        i32, value, {module.constant_int(i32, 0)}, false, "first");
    builder.create_store(module.constant_int(i32, 1), first);
    auto* second = builder.create_gep(
        i32, value, {module.constant_int(i32, 1)}, false, "second");
    builder.create_store(module.constant_int(i32, 2), second);
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    REQUIRE(emitted.text.find("call r7") != std::string::npos);
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(value);
    REQUIRE(colour != proposed.end());
    REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
    const std::string home = "r" + std::to_string(colour->second);
    CHECK(has_spill_pair(emitted.text, "call r7", home));
}

// A frame-resident value with one direct-store credit and the reuse tie-breaker
// has a 5-unit credit, enough that a spill pair (4 units) could look profitable
// if frame values were promoted. Promoting frame values measured worse in
// instructions and VM steps on the corpus, so the spill fallback only converts a
// callee colour's sole owner; this value stays in its frame slot.
TEST_CASE("KR232 does not promote a frame-resident value to a spill home") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {pointer}), Linkage::External);
    Function* barrier = module.add_function(
        "barrier", types.function_type(types.void_type(), {}), Linkage::External);
    barrier->declaration = true;
    auto* base = probe->add_parameter(pointer, "base");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* value = builder.create(krc::ir::Opcode::BitCast, pointer, {base}, "value");
    builder.create_call(barrier, {}, types.void_type(), "call");
    auto* first = builder.create_gep(
        i32, value, {module.constant_int(i32, 0)}, false, "first");
    builder.create_store(module.constant_int(i32, 1), first);
    auto* second = builder.create_gep(
        i32, value, {module.constant_int(i32, 1)}, false, "second");
    builder.create_load(i32, second, false, 0, "second.load");
    auto* third = builder.create_gep(
        i32, value, {module.constant_int(i32, 2)}, false, "third");
    builder.create_load(i32, third, false, 0, "third.load");
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(value);
    REQUIRE(colour != proposed.end());
    REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
    const std::string home = "r" + std::to_string(colour->second);
    CHECK_FALSE(has_spill_pair(emitted.text, "call barrier", home));
    CHECK(emitted.text.find("ld r8, [r13-") == std::string::npos);
    CHECK(emitted.text.find("ld r9, [r13-") == std::string::npos);
    CHECK(emitted.text.find("ld r10, [r13-") == std::string::npos);
    CHECK(emitted.text.find("ld r12, [r13-") == std::string::npos);
}

// Four direct-store bases live across one call. The caller pool proposes three
// homes and the spill/reload pair is cheaper than a callee colour for each, so
// those three become caller homes with a spill pair; the fourth value has no
// caller colour and keeps the last long-range home (R12).
TEST_CASE("KR232 spills three long-range values and keeps the fourth in R12") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {pointer, pointer, pointer, pointer}),
        Linkage::External);
    Function* barrier = module.add_function(
        "barrier", types.function_type(types.void_type(), {}), Linkage::External);
    barrier->declaration = true;
    auto* a = probe->add_parameter(pointer, "a");
    auto* b = probe->add_parameter(pointer, "b");
    auto* c = probe->add_parameter(pointer, "c");
    auto* d = probe->add_parameter(pointer, "d");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    const auto cast = [&](krc::ir::Value* source) {
        return builder.create(krc::ir::Opcode::BitCast, pointer, {source}, "base");
    };
    auto* x = cast(a);
    auto* y = cast(b);
    auto* z = cast(c);
    auto* w = cast(d);
    builder.create_call(barrier, {}, types.void_type(), "call");
    const auto two_stores = [&](krc::ir::Value* base) {
        auto* first = builder.create_gep(
            i32, base, {module.constant_int(i32, 0)}, false, "first");
        builder.create_store(module.constant_int(i32, 1), first);
        auto* second = builder.create_gep(
            i32, base, {module.constant_int(i32, 1)}, false, "second");
        builder.create_store(module.constant_int(i32, 2), second);
    };
    two_stores(x);
    two_stores(y);
    two_stores(z);
    two_stores(w);
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto proposed = proposed_caller_colours(*probe);
    int spilled = 0;
    bool spilled_r5 = false;
    for (const krc::ir::Value* value : {x, y, z, w}) {
        const auto colour = proposed.find(value);
        if (colour == proposed.end() || colour->second < 2 ||
            colour->second > 5) {
            continue;
        }
        ++spilled;
        if (colour->second == 5) {
            spilled_r5 = true;
        }
        std::string home = "r";
        home += std::to_string(colour->second);
        CHECK(has_spill_pair(emitted.text, "call barrier", home));
    }
    CHECK(spilled == 3);
    CHECK(spilled_r5);
    // The fourth value has no caller colour and keeps the last callee home.
    CHECK(emitted.text.find("ld r12, [r13-") != std::string::npos);
}

// A value defined in the entry block and read in the arm that does not call may
// keep a caller-saved home: the call in the other arm lies on no path from the
// definition to the use. The function contains a call, so a function-wide
// rejection would leave this value in a frame slot or pay for a callee-saved
// register.
TEST_CASE("KR232 keeps a caller home across blocks when the call is on another path") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {i32, i32}), Linkage::External);
    Function* barrier = module.add_function(
        "barrier", types.function_type(types.void_type(), {}), Linkage::External);
    barrier->declaration = true;
    auto* a = probe->add_parameter(i32, "a");
    auto* b = probe->add_parameter(i32, "b");
    BasicBlock* entry = probe->add_block("entry");
    BasicBlock* call_block = probe->add_block("call");
    BasicBlock* use_block = probe->add_block("use");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* value = builder.create_add(a, b, "value");
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, a, b);
    builder.create_cond_br(condition, call_block, use_block);
    builder.set_insert_point(call_block);
    builder.create_call(barrier, {}, types.void_type(), "barrier");
    builder.create_ret(module.constant_int(i32, 0));
    builder.set_insert_point(use_block);
    auto* result = builder.create_mul(value, value, "result");
    builder.create_ret(result);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(value);
    REQUIRE(colour != proposed.end());
    REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
    const std::string home = "r" + std::to_string(colour->second);
    // The threaded add writes the caller home in the entry block and the use
    // block reads it from there; the call arm never saves or reloads it. The
    // multiply names the home directly as its second operand instead of
    // copying it into R3 first.
    CHECK(emitted.text.find("add " + home + ", r3") != std::string::npos);
    const auto multiply = emitted.text.find("mul ");
    REQUIRE(multiply != std::string::npos);
    const auto multiply_end = emitted.text.find('\n', multiply);
    CHECK(emitted.text.substr(multiply, multiply_end - multiply)
              .find(home) != std::string::npos);
    CHECK(emitted.text.find("mov r3, " + home) == std::string::npos);
    CHECK(emitted.text.find("call barrier") != std::string::npos);
}

// The call is on every path from the definition to the use. Without a spill the
// caller home is unsafe; with a spill pair it would cost 4 units, more than the
// threaded value's 2-unit credit, so the value stays in its frame slot.
TEST_CASE("KR232 refuses a caller home when every path to a use crosses a call") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {i32, i32}), Linkage::External);
    Function* barrier = module.add_function(
        "barrier", types.function_type(types.void_type(), {}), Linkage::External);
    barrier->declaration = true;
    auto* a = probe->add_parameter(i32, "a");
    auto* b = probe->add_parameter(i32, "b");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* value = builder.create_add(a, b, "value");
    builder.create_call(barrier, {}, types.void_type(), "barrier");
    auto* result = builder.create_mul(value, value, "result");
    builder.create_ret(result);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto call = emitted.text.find("call barrier");
    REQUIRE(call != std::string::npos);
    const std::string before_call = emitted.text.substr(0, call);
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(value);
    REQUIRE(colour != proposed.end());
    REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
    const std::string home = "r" + std::to_string(colour->second);
    // The value stays in its frame slot across the call: its definition writes
    // the scratch register instead of the caller home, and the use reloads it.
    CHECK(before_call.find("add r6, r3") != std::string::npos);
    CHECK(before_call.find("add " + home + ", r3") == std::string::npos);
    CHECK(before_call.find("add r2, r3") == std::string::npos);
    CHECK(before_call.find("add r4, r3") == std::string::npos);
    CHECK(before_call.find("add r5, r3") == std::string::npos);
}

// The emitter fuses a single-use ICmp into the CondBr that consumes it: the ICmp
// is skipped and its operands are read at the branch. A call between the ICmp
// and the branch therefore still clobbers a caller home the compare operand
// needs, so the deferred read extends the value's live range to the branch. The
// value's 2-unit threaded credit does not repay a 4-unit spill pair, so it stays
// in its frame slot.
TEST_CASE("KR232 refuses a caller home when a fused compare reads it after a call") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {i32, i32}), Linkage::External);
    Function* barrier = module.add_function(
        "barrier", types.function_type(types.void_type(), {}), Linkage::External);
    barrier->declaration = true;
    auto* a = probe->add_parameter(i32, "a");
    auto* b = probe->add_parameter(i32, "b");
    BasicBlock* entry = probe->add_block("entry");
    BasicBlock* when_true = probe->add_block("true");
    BasicBlock* when_false = probe->add_block("false");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* value = builder.create_add(a, b, "value");
    auto* condition = builder.create_icmp(
        krc::ir::ICmpPredicate::Ne, value, module.constant_int(i32, 0));
    builder.create_call(barrier, {}, types.void_type(), "barrier");
    builder.create_cond_br(condition, when_true, when_false);
    builder.set_insert_point(when_true);
    builder.create_ret(module.constant_int(i32, 1));
    builder.set_insert_point(when_false);
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto call = emitted.text.find("call barrier");
    REQUIRE(call != std::string::npos);
    const std::string before_call = emitted.text.substr(0, call);
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(value);
    REQUIRE(colour != proposed.end());
    REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
    const std::string home = "r" + std::to_string(colour->second);
    // The compare is fused into the branch, so no compare is emitted before the
    // call; the value must stay in its frame slot until the branch reads it.
    CHECK(before_call.find("cmp ") == std::string::npos);
    CHECK(before_call.find("add r6, r3") != std::string::npos);
    CHECK(before_call.find("add " + home + ", r3") == std::string::npos);
    CHECK(emitted.text.find("cmp ") != std::string::npos);
}

// A value live across an aggregate Store must not sit in R5: the copy loop uses
// R5 as its word counter. Values in R2 and R4 are not written by the copy; the
// emitter audit records R3/R6/R7 as the copy pointers and R5 as the counter.
TEST_CASE("KR232 refuses R5 across an aggregate store") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr record = types.struct_type("S", {i32, i32}, {"x", "y"});
    const TypePtr record_pointer = types.pointer_type(record);
    Function* probe = module.add_function(
        "probe",
        types.function_type(i32, {i32, i32, record_pointer, record_pointer}),
        Linkage::External);
    auto* a = probe->add_parameter(i32, "a");
    auto* b = probe->add_parameter(i32, "b");
    auto* source = probe->add_parameter(record_pointer, "source");
    auto* destination = probe->add_parameter(record_pointer, "destination");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* first = builder.create_add(a, module.constant_int(i32, 1), "first");
    auto* second = builder.create_sub(b, module.constant_int(i32, 2), "second");
    auto* third = builder.create_mul(a, b, "third");
    auto* copy = builder.create_load(record, source, false, 0, "copy");
    builder.create_store(copy, destination);
    auto* sum = builder.create_add(first, second, "sum");
    auto* total = builder.create_add(sum, third, "total");
    builder.create_ret(total);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    // Every candidate feeds a use after the copy, so each one is live across
    // the aggregate Store. Check the definition each raw caller colour would
    // produce: the value proposed R5 must not be written there; R2 and R4 are
    // untouched by the copy and may survive.
    const std::string before_copy =
        emitted.text.substr(0, emitted.text.find("stb ["));
    const auto proposed = proposed_caller_colours(*probe);
    const std::array<std::pair<const krc::ir::Value*, const char*>, 3> candidates = {{
        {first, "add"}, {second, "sub"}, {third, "mul"}}};
    bool proposed_r5 = false;
    for (const auto& [value, mnemonic] : candidates) {
        const auto colour = proposed.find(value);
        if (colour == proposed.end()) {
            continue;
        }
        // The second operand may be a constant register directly (R1 for the
        // +1 of `first`) or the R3 scratch, so only the definition's destination
        // is asserted here.
        const std::string r5_definition = std::string(mnemonic) + " r5, ";
        if (colour->second == 5) {
            proposed_r5 = true;
            CHECK(before_copy.find(r5_definition) == std::string::npos);
        }
        if (colour->second == 4) {
            CHECK(before_copy.find(std::string(mnemonic) + " r4, ") !=
                  std::string::npos);
        }
        if (colour->second == 2) {
            CHECK(before_copy.find(std::string(mnemonic) + " r2, ") !=
                  std::string::npos);
        }
    }
    CHECK(proposed_r5);
    // The aggregate copy uses the compact post-increment forms for both
    // pointers rather than two follow-up ADDs.
    CHECK(emitted.text.find("ldbu r7, [r6]+") != std::string::npos);
    CHECK(emitted.text.find("stb [r3]+, r7") != std::string::npos);
    CHECK(emitted.text.find("add r6, #1\n  add r3, #1") == std::string::npos);
}

// A record-returning call is an aggregate operation whose call clobbers R2, R4
// and R5; a live value may only survive in a callee-saved register or the frame.
TEST_CASE("KR232 refuses R4 and R5 across a record-returning call") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr record = types.struct_type("S", {i32, i32}, {"x", "y"});
    Function* produce = module.add_function(
        "produce", types.function_type(record, {}), Linkage::External);
    produce->declaration = true;
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {i32, i32}), Linkage::External);
    auto* a = probe->add_parameter(i32, "a");
    auto* b = probe->add_parameter(i32, "b");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* first = builder.create_add(a, module.constant_int(i32, 1), "first");
    auto* second = builder.create_sub(b, module.constant_int(i32, 2), "second");
    auto* third = builder.create_mul(a, b, "third");
    builder.create_call(produce, {}, record, "record");
    auto* sum = builder.create_add(first, second, "sum");
    auto* total = builder.create_add(sum, third, "total");
    builder.create_ret(total);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto call = emitted.text.find("call produce");
    REQUIRE(call != std::string::npos);
    const std::string before_call = emitted.text.substr(0, call);
    const auto proposed = proposed_caller_colours(*probe);
    const std::array<std::pair<const krc::ir::Value*, const char*>, 3> candidates = {{
        {first, "add"}, {second, "sub"}, {third, "mul"}}};
    bool proposed_caller = false;
    for (const auto& [value, mnemonic] : candidates) {
        const auto colour = proposed.find(value);
        if (colour == proposed.end() || colour->second < 2 ||
            colour->second > 5) {
            continue;
        }
        proposed_caller = true;
        // The record-returning call clobbers R2, R4 and R5, so the value may
        // not be homed in any caller register.
        for (const char* reg : {"r2", "r4", "r5"}) {
            CHECK(before_call.find(std::string(mnemonic) + " " + reg + ", r3") ==
                  std::string::npos);
        }
    }
    CHECK(proposed_caller);
}

// R5 is a caller-saved colour like R2 and R4: a block-local threaded binary
// result assigned R5 is computed directly into R5 and read from there, with no
// frame store or reload between the definition and the use.
TEST_CASE("KR232 threads a block-local result into R5") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {i32, i32, i32}), Linkage::External);
    auto* a = probe->add_parameter(i32, "a");
    auto* b = probe->add_parameter(i32, "b");
    auto* c = probe->add_parameter(i32, "c");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* first = builder.create_add(a, module.constant_int(i32, 1), "first");
    auto* second = builder.create_add(b, module.constant_int(i32, 2), "second");
    auto* third = builder.create_add(c, module.constant_int(i32, 3), "third");
    auto* sum = builder.create_add(first, second, "sum");
    auto* total = builder.create_add(sum, third, "total");
    builder.create_ret(total);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto proposed = proposed_caller_colours(*probe);
    bool threaded_r5 = false;
    for (const krc::ir::Value* value : {first, second, third}) {
        const auto colour = proposed.find(value);
        if (colour == proposed.end() || colour->second != 5) {
            continue;
        }
        threaded_r5 = true;
        CHECK(emitted.text.find("add r5, r3") != std::string::npos);
        // The later add reads the R5 home directly as its second operand; the
        // old form copied it into R3 first.
        bool consumed_directly = false;
        std::istringstream stream{emitted.text};
        std::string line;
        while (std::getline(stream, line)) {
            if (line.rfind("  add ", 0) == 0 &&
                line.find(", r5") != std::string::npos) {
                consumed_directly = true;
            }
        }
        CHECK(consumed_directly);
        CHECK(emitted.text.find("mov r3, r5") == std::string::npos);
    }
    CHECK(threaded_r5);
}

// The emitter fills R2, R3, R4 and R5 in integer argument order. A value homed
// in a register that an earlier argument overwrites would be read as the wrong
// word; the clobber model refuses that home even though the call is the value's
// only use. A spill before the setup cannot repair an overwrite that happens
// before the value is read. This is the argument-setup half of the use rule.
TEST_CASE("KR232 does not keep an argument value in a register an earlier argument overwrites") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* consume = module.add_function(
        "consume", types.function_type(i32, {i32, i32}), Linkage::External);
    consume->declaration = true;
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {i32, i32}), Linkage::External);
    auto* a = probe->add_parameter(i32, "a");
    auto* b = probe->add_parameter(i32, "b");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* value = builder.create_add(a, b, "value");
    auto* result = builder.create_call(
        consume, {module.constant_int(i32, 0), value}, i32, "result");
    builder.create_ret(result);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(value);
    REQUIRE(colour != proposed.end());
    // The raw allocator proposes R2 (the first argument register) for the
    // value; the earlier constant argument overwrites R2 before the value's
    // second-argument read, so that home must be refused.
    REQUIRE(colour->second == 2);
    CHECK(emitted.text.find("call consume") != std::string::npos);
    CHECK(emitted.text.find("add r6, r3") != std::string::npos);
    CHECK(emitted.text.find("add r2, r3") == std::string::npos);
    CHECK(emitted.text.find("mov r2, r0") != std::string::npos);
    CHECK(emitted.text.find("mov r3, r6") != std::string::npos);
}

// An indirect call materialises its callee pointer into R7 after every argument
// is in place. With four integer arguments that fills R2-R5, so a callee pointer
// homed in any caller register would already have been overwritten by the time
// it is read; a spill before the setup cannot repair that, so the callee home
// must fall back to the frame/scratch path.
TEST_CASE("KR232 does not keep an indirect callee in a register an argument overwrites") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr function_type =
        types.function_type(i32, {i32, i32, i32, i32});
    const TypePtr function_pointer = types.pointer_type(function_type);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {function_pointer}), Linkage::External);
    auto* pointer = probe->add_parameter(function_pointer, "pointer");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* callee = builder.create_add(pointer, pointer, "callee");
    auto* result = builder.create_call(
        callee,
        {module.constant_int(i32, 0), module.constant_int(i32, 1),
         module.constant_int(i32, 2), module.constant_int(i32, 3)},
        i32, "result");
    builder.create_ret(result);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto call = emitted.text.find("call r7");
    REQUIRE(call != std::string::npos);
    const std::string before_call = emitted.text.substr(0, call);
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(callee);
    REQUIRE(colour != proposed.end());
    REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
    const std::string home = "r" + std::to_string(colour->second);
    // The four integer arguments fill R2, R3, R4 and R5 before the callee is
    // read, so the callee pointer must come from the scratch/frame path.
    CHECK(before_call.find("mov r2, r0") != std::string::npos);
    CHECK(before_call.find("mov r3, r1") != std::string::npos);
    CHECK(before_call.find("ld r4, #2") != std::string::npos);
    CHECK(before_call.find("ld r5, #3") != std::string::npos);
    CHECK(before_call.find("add r6, r3") != std::string::npos);
    CHECK(before_call.find("add " + home + ", r3") == std::string::npos);
    CHECK(before_call.find("mov r7, r6") != std::string::npos);
}

// Allocation is active at -O1, and a debug-homed source value that crosses a
// call keeps its frame home: the home is written once at the definition, the
// spill pair's store is unnecessary, and a reload restores the caller home
// after the call. The debugger's frame-based read stays valid throughout.
TEST_CASE("KR232 spills a debug-homed source around a call and keeps its frame home") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {pointer}), Linkage::External);
    Function* barrier = module.add_function(
        "barrier", types.function_type(types.void_type(), {}), Linkage::External);
    barrier->declaration = true;
    auto* base = probe->add_parameter(pointer, "base");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(pointer, 0, "status.addr");
    auto* value = builder.create(krc::ir::Opcode::BitCast, pointer, {base}, "status");
    builder.create_store(value, status);
    builder.create_call(barrier, {}, types.void_type(), "call");
    auto* first = builder.create_gep(
        i32, value, {module.constant_int(i32, 0)}, false, "first");
    builder.create_store(module.constant_int(i32, 1), first);
    auto* second = builder.create_gep(
        i32, value, {module.constant_int(i32, 1)}, false, "second");
    builder.create_store(module.constant_int(i32, 2), second);
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted =
        emit_assembly(module, krc::backend::OptimizationLevel::O1);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const std::string& text = emitted.text;
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(value);
    REQUIRE(colour != proposed.end());
    REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
    const std::string home = "r" + std::to_string(colour->second);
    // The callee colour is replaced by the caller home plus a reload; the old
    // save/restore pair is gone.
    CHECK(text.find("ld r8, [r13-") == std::string::npos);
    CHECK(text.find("ld r9, [r13-") == std::string::npos);
    CHECK(text.find("ld r10, [r13-") == std::string::npos);
    CHECK(text.find("ld r12, [r13-") == std::string::npos);
    const auto debug = text.find(".debug_var probe status -");
    REQUIRE(debug != std::string::npos);
    std::size_t at = debug + std::string(".debug_var probe status -").size();
    std::size_t offset_end = at;
    while (offset_end < text.size() && text[offset_end] >= '0' &&
           text[offset_end] <= '9') {
        ++offset_end;
    }
    const std::string offset = text.substr(at, offset_end - at);
    // The debug home is written once at the definition, before the call; the
    // spill pair adds no second store because the home already holds the value.
    CHECK(count_occurrences(text, "st [r13-" + offset + "], " + home) == 1u);
    const auto call = text.find("call barrier");
    REQUIRE(call != std::string::npos);
    const auto debug_store = text.find("st [r13-" + offset + "], " + home);
    REQUIRE(debug_store != std::string::npos);
    CHECK(debug_store < call);
    const std::string after_call = text.substr(call);
    CHECK(after_call.find("ld " + home + ", [r13-" + offset + "]") !=
          std::string::npos);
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
    CHECK(emitted.text.find(".debug_var probe status -4 ") != std::string::npos);
}

// A parameter alloca that is read and rewritten uses the ABI home for its whole
// life: the initialising copy and the alloca word disappear, and the debug
// record names the ABI slot. The parameter may still be read in the entry block
// before the first rewrite.
TEST_CASE("KR232 coalesces a rewritten parameter alloca") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i32, 0, "seed.addr");
    builder.create_store(seed, home);
    auto* next = builder.create_add(seed, module.constant_int(i32, 1), "next");
    builder.create_store(next, home);
    auto* loaded = builder.create_load(i32, home, false, 0, "seed.load");
    builder.create_ret(loaded);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find(".debug_var probe seed -4 ") != std::string::npos);
    // No copy from the ABI home into a second slot: the rewrite writes the ABI
    // home directly and the load reads it.
    CHECK(emitted.text.find("ld r6, [r13-4]\n  st [r13-") ==
          std::string::npos);
}

// The ABI home now holds the variable, so a read of the parameter after the
// first rewrite would see the rewritten value. That shape stays uncoalesced.
TEST_CASE("KR232 keeps a parameter read after its alloca is rewritten") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i32, 0, "seed.addr");
    builder.create_store(seed, home);
    auto* next = builder.create_add(seed, module.constant_int(i32, 1), "next");
    builder.create_store(next, home);
    auto* later = builder.create_add(seed, module.constant_int(i32, 2), "later");
    builder.create_ret(later);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    // The alloca keeps its own frame word: the debug record names -12 and the
    // ABI home is copied into it.
    CHECK(emitted.text.find(".debug_var probe seed -12 ") != std::string::npos);
    CHECK(emitted.text.find("st [r13-12], ") != std::string::npos);
}

// Only the parameter's own `<parameter>.addr` alloca aliases the ABI home. A
// differently named local initialised from the parameter keeps its own slot.
TEST_CASE("KR232 refuses to alias a differently named parameter copy") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i32, 0, "copy.addr");
    builder.create_store(seed, home);
    auto* next = builder.create_add(seed, module.constant_int(i32, 1), "next");
    builder.create_store(next, home);
    auto* loaded = builder.create_load(i32, home, false, 0, "copy.load");
    builder.create_ret(loaded);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find(".debug_var probe copy -12 ") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe copy -4 ") == std::string::npos);
    CHECK(emitted.text.find("st [r13-12], ") != std::string::npos);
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *function, krc::backend::OptimizationLevel::O2)));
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
    CHECK(has_enter(emitted.text, frame_bytes_of(module, *probe, krc::backend::OptimizationLevel::O2)));
    CHECK(emitted.text.find(".debug_var probe wide -24 f64 8") != std::string::npos);
}

// `frame_bytes()` and the emitted `enter #N` are one number: the layout is
// computed once and both read it. The shapes cover the cases the old separate
// computation got wrong -- no frame, one slot, parameters (which the reporter
// omitted), an eight-byte parameter, and a conditional pointer load like
// BalancedTree::heightOf. A declaration emits no body, so its reported frame is
// zero.
TEST_CASE("KR232 frame_bytes is the emitted ENTER") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr i32_ptr = types.pointer_type(i32);
    const TypePtr f64 = types.float_type(64);
    IRBuilder builder(types);

    Function* plain = module.add_function(
        "plain", types.function_type(i32, {}), Linkage::External);
    BasicBlock* plain_entry = plain->add_block("entry");
    builder.set_insert_point(plain_entry);
    builder.create_ret(module.constant_int(i32, 42));

    Function* one = module.add_function(
        "one", types.function_type(i32, {i32}), Linkage::External);
    auto* one_parameter = one->add_parameter(i32, "a");
    BasicBlock* one_entry = one->add_block("entry");
    builder.set_insert_point(one_entry);
    builder.create_ret(one_parameter);

    Function* calc = module.add_function(
        "calc", types.function_type(i32, {i32, i32}), Linkage::External);
    auto* calc_first = calc->add_parameter(i32, "a");
    auto* calc_second = calc->add_parameter(i32, "b");
    BasicBlock* calc_entry = calc->add_block("entry");
    builder.set_insert_point(calc_entry);
    auto* sum = builder.create_add(calc_first, calc_second, "sum");
    auto* product = builder.create_mul(sum, calc_second, "product");
    builder.create_ret(product);

    // The BalancedTree::heightOf shape: two control-flow arms, one returning a
    // constant and one loading through the parameter.
    Function* height = module.add_function(
        "height", types.function_type(i32, {i32_ptr}), Linkage::External);
    auto* node = height->add_parameter(i32_ptr, "node");
    BasicBlock* height_entry = height->add_block("entry");
    BasicBlock* height_zero = height->add_block("zero");
    BasicBlock* height_load = height->add_block("load");
    builder.set_insert_point(height_entry);
    auto* is_null = builder.create_icmp(krc::ir::ICmpPredicate::Eq, node,
                                        module.constant_null(i32_ptr));
    builder.create_cond_br(is_null, height_zero, height_load);
    builder.set_insert_point(height_zero);
    builder.create_ret(module.constant_int(i32, 0));
    builder.set_insert_point(height_load);
    auto* loaded = builder.create_load(i32, node);
    builder.create_ret(loaded);

    Function* wide = module.add_function(
        "wide", types.function_type(f64, {f64}), Linkage::External);
    auto* wide_parameter = wide->add_parameter(f64, "x");
    BasicBlock* wide_entry = wide->add_block("entry");
    builder.set_insert_point(wide_entry);
    builder.create_ret(wide_parameter);

    Function* declaration = module.add_function(
        "external_helper", types.function_type(i32, {i32}), Linkage::External);
    declaration->declaration = true;

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const std::vector<const Function*> definitions = {plain, one, calc, height, wide};
    const std::vector<std::uint32_t> enters = emitted_enter_bytes(emitted.text);
    REQUIRE(enters.size() == definitions.size());
    const auto directives = debug_function_frames(emitted.text);
    for (std::size_t index = 0; index < definitions.size(); ++index) {
        CAPTURE(index);
        CAPTURE(definitions[index]->name);
        CHECK(frame_bytes_of(module, *definitions[index],
                             krc::backend::OptimizationLevel::O2) ==
              enters[index]);
        REQUIRE(directives.count(definitions[index]->name) == 1u);
        CHECK(directives.at(definitions[index]->name) == enters[index]);
    }
    CHECK(frame_bytes_of(module, *declaration) == 0u);
}

// The BalancedTree::heightOf regression shape. The frame offsets live in the
// parameter stores at -4/-8, the live return slot at -28, the two conservative
// value slots at -16/-20 (a pointer load may observe them), and a dead store to
// -24 after the return value is loaded. The module also holds a function that
// records a variable at -24. A module-wide union of `.debug_var` offsets kept
// heightOf's dead -24 store merely because the other function used that
// displacement; a per-function set removes it and keeps the function's own
// recorded stores.
TEST_CASE("KR232 recorded frame slots are per function") {
    const std::string input =
        ".text\n"
        "BalancedTree_maximum:\n"
        ".LBalancedTree_maximum.begin:\n"
        ".debug_function BalancedTree::maximum BalancedTree_maximum 24 i32\n"
        "  enter #24, #0\n"
        ".debug_var BalancedTree_maximum right -24 i32 4\n"
        "  st [r13-24], r3\n"
        "  ld r2, [r13-24]\n"
        "  leave #0\n"
        "  ret\n"
        ".LBalancedTree_maximum.end:\n"
        "BalancedTree_heightOf:\n"
        ".LBalancedTree_heightOf.begin:\n"
        ".debug_function BalancedTree::heightOf BalancedTree_heightOf 28 i32\n"
        "  enter #28, #0\n"
        ".debug_var BalancedTree_heightOf this -4 ptr<BalancedTree> 4\n"
        ".debug_var BalancedTree_heightOf node -8 ptr<TreeNode> 4\n"
        "  st [r13-4], r2\n"
        "  st [r13-8], r3\n"
        "  ld r6, [r13-8]\n"
        "  cmp r6, r0\n"
        "  bne .Lf5_bb2\n"
        "  mov r6, r0\n"
        "  st [r13-28], r6\n"
        "  bra .Lf5_bb3\n"
        ".Lf5_bb2:\n"
        "  st [r13-16], r6\n"
        "  add r6, #12\n"
        "  st [r13-20], r6\n"
        "  ld r6, [r6]\n"
        "  st [r13-28], r6\n"
        ".Lf5_bb3:\n"
        "  ld r2, [r13-28]\n"
        "  st [r13-24], r2\n"
        "  leave #0\n"
        "  ret\n"
        ".LBalancedTree_heightOf.end:\n";

    const std::string output = krc::backend::eliminate_dead_frame_stores(input);
    // heightOf's own recorded parameter stores and its live slots survive.
    CHECK(output.find("st [r13-4], r2") != std::string::npos);
    CHECK(output.find("st [r13-8], r3") != std::string::npos);
    CHECK(output.find("st [r13-28], r6") != std::string::npos);
    // -16 and -20 are ordinary value slots whose address the function never
    // forms, so the pointer load cannot observe them: both stores go. The
    // per-function debug set, not a blanket pointer barrier, decides what
    // survives.
    CHECK(output.find("st [r13-16], r6") == std::string::npos);
    CHECK(output.find("st [r13-20], r6") == std::string::npos);
    // The dead -24 store goes: another function recording -24 is not this
    // function's debug observation.
    CHECK(output.find("st [r13-24], r2") == std::string::npos);
    // The other function's own recorded -24 store is observable and stays.
    CHECK(output.find("st [r13-24], r3") != std::string::npos);
}

// The straight-line dead-store pass reads the same per-function set: an earlier
// store overwritten before any read is dead in a function that does not record
// the slot, and observable in a function that does.
TEST_CASE("KR232 local dead stores use the per-function recorded slots") {
    const std::string input =
        ".text\n"
        "keeper:\n"
        ".Lkeeper.begin:\n"
        ".debug_function keeper keeper 12 i32\n"
        "  enter #12, #0\n"
        ".debug_var keeper x -8 i32 4\n"
        "  st [r13-8], r2\n"
        "  st [r13-8], r3\n"
        "  ld r2, [r13-8]\n"
        "  ret\n"
        ".Lkeeper.end:\n"
        "victim:\n"
        ".Lvictim.begin:\n"
        ".debug_function victim victim 12 i32\n"
        "  enter #12, #0\n"
        "  st [r13-8], r2\n"
        "  st [r13-8], r3\n"
        "  ld r2, [r13-8]\n"
        "  ret\n"
        ".Lvictim.end:\n";

    const std::string output =
        krc::backend::eliminate_local_dead_frame_stores(input);
    // `keeper` records -8, so its overwritten store is a debug-visible value.
    CHECK(count_occurrences(output, "st [r13-8], r2") == 1u);
    CHECK(count_occurrences(output, "st [r13-8], r3") == 2u);
    CHECK(output.find("st [r13-8], r2") != std::string::npos);
}

// A by-value record parameter travels as a hidden pointer, and the debugger
// dereferences the pointer home a `.debug_var_indirect` record names. That store
// has no program reader, but it is the only way the debugger reaches the object,
// so the per-function recorded set keeps it.
TEST_CASE("KR232 keeps an indirect debug record's pointer home") {
    const std::string input =
        ".text\n"
        "by_value:\n"
        ".Lby_value.begin:\n"
        ".debug_function by_value by_value 4 i32\n"
        "  enter #4, #0\n"
        ".debug_var_indirect by_value s -4 S 8\n"
        "  st [r13-4], r2\n"
        "  mov r2, #1\n"
        "  leave #0\n"
        "  ret\n"
        ".Lby_value.end:\n";
    const std::string output = krc::backend::eliminate_dead_frame_stores(input);
    CHECK(output.find("st [r13-4], r2") != std::string::npos);
}

// Folding `mov r5, r6` into a `ld r6, [r7]` producer moves the destination to
// R5, so R6 must be dead afterwards. A later store of the same value still names
// R6; moving the producer away would leave that store reading a stale register.
TEST_CASE("KR232 refuses an argument-move fold when R6 is still read") {
    const std::string input =
        ".Lf:\n"
        "  ld r6, [r7]\n"
        "  st [r13-8], r6\n"
        "  mov r5, r6\n"
        "  st [r13-12], r6\n"
        "  ret\n";
    const auto output = krc::backend::coalesce_argument_moves(input);
    CHECK(output.find("mov r5, r6") != std::string::npos);
    CHECK(output.find("ld r5, [r7]") == std::string::npos);
    CHECK(output.find("st [r13-12], r6") != std::string::npos);
}

TEST_CASE("KR232 folds an argument move when R6 is dead afterwards") {
    const std::string input =
        ".Lf:\n"
        "  ld r6, [r7]\n"
        "  st [r13-8], r6\n"
        "  mov r5, r6\n"
        "  st [r13-12], r5\n"
        "  ret\n";
    const auto output = krc::backend::coalesce_argument_moves(input);
    CHECK(output.find("mov r5, r6") == std::string::npos);
    CHECK(output.find("ld r5, [r7]") != std::string::npos);
    CHECK(output.find("st [r13-8], r5") != std::string::npos);
}

// `--dump-stats` is the frame oracle's other consumer. It must report the frame
// the emitted `enter #N` allocates, from the kr232 layout, and a declaration has
// no emitted body so it reports zero. Before the dispatch fix this path called
// the kr32 layout for a kr232 module, so every reported frame was a kr32 frame.
TEST_CASE("KR232 stats report the emitted frame") {
    const std::string source =
        "extern int helper(int);\n"
        "int one(int a) { return a; }\n"
        "int two(void) { return 7; }\n"
        "int three(int a, int b) { return one(a) + two() + helper(b); }\n";
    krc::toolchain::Options options;
    options.target = krc::toolchain::Target::Kr232;
    options.optimize = 2;
    options.dump_stats = true;
    options.stage = krc::toolchain::Stage::Assembly;
    options.source_name = "stats.c";
    const krc::toolchain::Source unit{"stats.c", source};
    const krc::toolchain::CompileResult result =
        krc::toolchain::compile(unit, options);
    REQUIRE(result.ok);
    REQUIRE(result.stats.find("stats\tTOTAL") != std::string::npos);

    const auto stats = stats_frames(result.stats);
    const auto emitted = debug_function_frames(result.assembly);
    // The declaration reaches the stats table with no emitted frame.
    REQUIRE(stats.count("helper") == 1u);
    CHECK(stats.at("helper") == 0u);
    std::uint32_t total = 0;
    // Named references rather than a structured binding: Clang 14 rejects capturing
    // a structured binding in CAPTURE's lambda.
    for (const auto& entry : emitted) {
        const std::string& symbol = entry.first;
        const std::uint32_t frame = entry.second;
        CAPTURE(symbol);
        REQUIRE(stats.count(symbol) == 1u);
        CHECK(stats.at(symbol) == frame);
        total += frame;
    }
    CHECK(stats.at("TOTAL") == total);
    // And the emitted record agrees with the emitted ENTER operand.
    std::vector<std::uint32_t> enters = emitted_enter_bytes(result.assembly);
    std::vector<std::uint32_t> directive_frames;
    directive_frames.reserve(emitted.size());
    for (const auto& [symbol, frame] : emitted) {
        (void)symbol;
        directive_frames.push_back(frame);
    }
    REQUIRE(enters.size() == directive_frames.size());
    std::sort(enters.begin(), enters.end());
    std::sort(directive_frames.begin(), directive_frames.end());
    CHECK(enters == directive_frames);
}

// Observation #1: a single-use constant-offset GEP immediately before a load
// folds its offset into the load's displacement. All five load mnemonics take
// the folded form, including signed d16/d32 and a negative index.
TEST_CASE("KR232 folds constant GEP offsets into load addressing") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i8 = types.int_type(8, true);
    const TypePtr i8u = types.int_type(8, false);
    const TypePtr i16 = types.int_type(16, true);
    const TypePtr i16u = types.int_type(16, false);
    const TypePtr i32 = types.int_type(32);

    {
        Function* probe = module.add_function(
            "load_bytes", types.function_type(i32, {types.pointer_type(i8)}),
            Linkage::External);
        auto* base = probe->add_parameter(types.pointer_type(i8), "base");
        BasicBlock* entry = probe->add_block("entry");
        IRBuilder builder(types);
        builder.set_insert_point(entry);
        auto* first = builder.create_gep(
            i8, base, {module.constant_int(i32, 1)}, false, "first");
        auto* first_value =
            builder.create_load(i8u, first, false, 0, "first_value");
        auto* zero =
            builder.create(krc::ir::Opcode::ZExt, i32, {first_value}, "zero");
        auto* second = builder.create_gep(
            i8, base, {module.constant_int(i32, 2)}, false, "second");
        auto* second_value =
            builder.create_load(i8, second, false, 0, "second_value");
        auto* sign =
            builder.create(krc::ir::Opcode::SExt, i32, {second_value}, "sign");
        builder.create_ret(builder.create_add(zero, sign, "sum"));
    }
    {
        Function* probe = module.add_function(
            "load_halves", types.function_type(i32, {types.pointer_type(i16)}),
            Linkage::External);
        auto* base = probe->add_parameter(types.pointer_type(i16), "base");
        BasicBlock* entry = probe->add_block("entry");
        IRBuilder builder(types);
        builder.set_insert_point(entry);
        auto* first = builder.create_gep(
            i16, base, {module.constant_int(i32, 2)}, false, "first");
        auto* first_value =
            builder.create_load(i16u, first, false, 0, "first_value");
        auto* zero =
            builder.create(krc::ir::Opcode::ZExt, i32, {first_value}, "zero");
        auto* second = builder.create_gep(
            i16, base, {module.constant_int(i32, 3)}, false, "second");
        auto* second_value =
            builder.create_load(i16, second, false, 0, "second_value");
        auto* sign =
            builder.create(krc::ir::Opcode::SExt, i32, {second_value}, "sign");
        builder.create_ret(builder.create_add(zero, sign, "sum"));
    }
    {
        Function* probe = module.add_function(
            "load_words", types.function_type(i32, {types.pointer_type(i32)}),
            Linkage::External);
        auto* base = probe->add_parameter(types.pointer_type(i32), "base");
        BasicBlock* entry = probe->add_block("entry");
        IRBuilder builder(types);
        builder.set_insert_point(entry);
        auto* first = builder.create_gep(
            i32, base, {module.constant_int(i32, 2)}, false, "first");
        auto* first_value = builder.create_load(i32, first, false, 0, "first_value");
        auto* second = builder.create_gep(
            i32, base, {module.constant_int(i32, -1)}, false, "second");
        auto* second_value =
            builder.create_load(i32, second, false, 0, "second_value");
        auto* third = builder.create_gep(
            i32, base, {module.constant_int(i32, 250)}, false, "third");
        auto* third_value = builder.create_load(i32, third, false, 0, "third_value");
        auto* fourth = builder.create_gep(
            i32, base, {module.constant_int(i32, 25000)}, false, "fourth");
        auto* fourth_value =
            builder.create_load(i32, fourth, false, 0, "fourth_value");
        auto* sum = builder.create_add(first_value, second_value, "sum");
        sum = builder.create_add(sum, third_value, "sum2");
        sum = builder.create_add(sum, fourth_value, "sum3");
        builder.create_ret(sum);
    }

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const std::string& text = emitted.text;
    CHECK(has_direct_load(text, "ldbu ", "+1]"));
    CHECK(has_direct_load(text, "ldbs ", "+2]"));
    CHECK(has_direct_load(text, "ldhu ", "+4]"));
    CHECK(has_direct_load(text, "ldhs ", "+6]"));
    CHECK(has_direct_load(text, "ld ", "+8]"));
    CHECK(has_direct_load(text, "ld ", "-4]"));
    CHECK(has_direct_load(text, "ld ", "+1000]"));
    CHECK(has_direct_load(text, "ld ", "+100000]"));
}

// A struct member and an array element can arrive as a chain of two constant
// GEPs. Both offsets fold into the load, so no intermediate address is computed.
TEST_CASE("KR232 folds a chain of constant GEPs into one load displacement") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i8 = types.int_type(8, true);
    const TypePtr i32 = types.int_type(32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {types.pointer_type(i8)}),
        Linkage::External);
    auto* base = probe->add_parameter(types.pointer_type(i8), "base");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* member = builder.create_gep(
        i8, base, {module.constant_int(i32, 10)}, false, "member");
    auto* element = builder.create_gep(
        i8, member, {module.constant_int(i32, 1)}, false, "element");
    auto* value = builder.create_load(i8, element, false, 0, "value");
    auto* extended =
        builder.create(krc::ir::Opcode::SExt, i32, {value}, "extended");
    builder.create_ret(extended);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(has_direct_load(emitted.text, "ldbs ", "+11]"));
    CHECK(emitted.text.find("add ") == std::string::npos);
}

// An alloca base has no register home, but its frame address is known: a
// constant GEP on it becomes the direct [r13-N] form with no LEA or ADD.
TEST_CASE("KR232 folds an alloca-base GEP into a direct frame load") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr array = types.array_type(i32, 2);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {}), Linkage::External);
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(array, 4, "slot");
    auto* element = builder.create_gep(
        array, slot, {module.constant_int(i32, 0), module.constant_int(i32, 1)},
        false, "element");
    auto* value = builder.create_load(i32, element, false, 0, "value");
    builder.create_ret(value);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const std::string& text = emitted.text;
    // The two-word alloca sits at FP-20..FP-13, so its second element is
    // FP-16; the load names that frame slot directly.
    CHECK(text.find("ld r2, [r13-16]") != std::string::npos);
    CHECK(text.find("lea ") == std::string::npos);
    CHECK(text.find("add r") == std::string::npos);
}

// A GEP with another use must keep its own computation: both loads then read
// the same address value. The folded form would have changed the first load.
TEST_CASE("KR232 does not fold a GEP shared by two loads") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {types.pointer_type(i32)}),
        Linkage::External);
    auto* base = probe->add_parameter(types.pointer_type(i32), "base");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* element = builder.create_gep(
        i32, base, {module.constant_int(i32, 1)}, false, "element");
    auto* first = builder.create_load(i32, element, false, 0, "first");
    auto* second = builder.create_load(i32, element, false, 0, "second");
    builder.create_ret(builder.create_add(first, second, "sum"));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(has_line_with(emitted.text, "add ", "#4"));
    CHECK_FALSE(has_direct_load(emitted.text, "ld ", "+4]"));
}

// A parameter slot (like a global or alloca) is stable, so a GEP separated
// from its load by other work can still fold: the base address is read when the
// load runs, not when the GEP appeared.
TEST_CASE("KR232 folds a stable-base GEP separated from its load") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {types.pointer_type(i32)}),
        Linkage::External);
    auto* base = probe->add_parameter(types.pointer_type(i32), "base");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* element = builder.create_gep(
        i32, base, {module.constant_int(i32, 1)}, false, "element");
    auto* first = builder.create_load(i32, base, false, 0, "first");
    auto* second = builder.create_load(i32, element, false, 0, "second");
    builder.create_ret(builder.create_add(first, second, "sum"));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(has_direct_load(emitted.text, "ld ", "+4]"));
    CHECK_FALSE(has_line_with(emitted.text, "add ", "#4"));
}

// A base defined by an instruction with no home (a loaded pointer, say) is
// only in its frame slot/scratch until the GEP runs. If the load is separated
// from the GEP, that slot may be reused first, so the address must stay with
// the GEP.
TEST_CASE("KR232 keeps a GEP separated from its load when the base has no home") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    Function* probe = module.add_function(
        "probe",
        types.function_type(i32, {types.pointer_type(pointer), pointer}),
        Linkage::External);
    auto* slot = probe->add_parameter(types.pointer_type(pointer), "slot");
    auto* data = probe->add_parameter(pointer, "data");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* base = builder.create_load(pointer, slot, false, 0, "base");
    auto* element = builder.create_gep(
        i32, base, {module.constant_int(i32, 1)}, false, "element");
    auto* first = builder.create_load(i32, data, false, 0, "first");
    auto* second = builder.create_load(i32, element, false, 0, "second");
    builder.create_ret(builder.create_add(first, second, "sum"));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(has_line_with(emitted.text, "add ", "#4"));
    CHECK_FALSE(has_direct_load(emitted.text, "ld ", "+4]"));
}

// A variable index has no constant byte offset to name; the scaled index is
// still computed and added at run time.
TEST_CASE("KR232 does not fold a dynamic-index GEP into a load") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* probe = module.add_function(
        "probe",
        types.function_type(
            i32, {types.pointer_type(i32), i32}),
        Linkage::External);
    auto* base = probe->add_parameter(types.pointer_type(i32), "base");
    auto* index = probe->add_parameter(i32, "index");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* element =
        builder.create_gep(i32, base, {index}, false, "element");
    auto* value = builder.create_load(i32, element, false, 0, "value");
    builder.create_ret(value);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(has_line_with(emitted.text, "shl ", "#2"));
    CHECK_FALSE(has_direct_load(emitted.text, "ld ", "+4]"));
}

// Observation #3: a load result with an allocated home is loaded straight into
// that home, and a folded GEP whose base has a home names it as the base
// register of the displacement form. Three constant GEP loads give the pointer
// base enough uses to earn a caller home.
TEST_CASE("KR232 loads into an allocated home and folds a base-home GEP") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i8 = types.int_type(8);
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i8);
    auto* slot = module.add_global("pointer_slot", pointer);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {}), Linkage::External);
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* base = builder.create_load(pointer, slot, false, 0, "base");
    auto* first = builder.create_gep(
        i8, base, {module.constant_int(i32, 0)}, false, "first");
    auto* first_value = builder.create_load(i32, first, false, 0, "first_value");
    auto* second = builder.create_gep(
        i8, base, {module.constant_int(i32, 4)}, false, "second");
    auto* second_value =
        builder.create_load(i32, second, false, 0, "second_value");
    auto* third = builder.create_gep(
        i8, base, {module.constant_int(i32, 8)}, false, "third");
    auto* third_value = builder.create_load(i32, third, false, 0, "third_value");
    auto* sum = builder.create_add(first_value, second_value, "sum");
    sum = builder.create_add(sum, third_value, "sum2");
    builder.create_ret(sum);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    const auto proposed = proposed_caller_colours(*probe);
    const auto colour = proposed.find(base);
    REQUIRE(colour != proposed.end());
    REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
    const std::string home = "r" + std::to_string(colour->second);
    // The base load writes its home directly instead of moving R6 into it.
    CHECK(emitted.text.find("ld " + home + ", [r7]") != std::string::npos);
    CHECK(emitted.text.find("mov " + home + ", r6") == std::string::npos);
    // The folded loads name the home base and their displacements.
    CHECK(has_line_with(emitted.text, "ld ", "[" + home + "+4]"));
    CHECK(has_line_with(emitted.text, "ld ", "[" + home + "+8]"));
    CHECK_FALSE(has_line_with(emitted.text, "add ", "#4"));
    CHECK_FALSE(has_line_with(emitted.text, "add ", "#8"));
}

// Observation #3: an allocated home is read directly by compares and stores
// instead of being copied into a scratch register first.
TEST_CASE("KR232 uses an allocated home directly in compares and stores") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);

    // Compare: `cmp home, r0` instead of `mov r6, home; cmp r6, r0`.
    {
        Function* probe = module.add_function(
            "compare", types.function_type(i32, {i32, i32}), Linkage::External);
        auto* a = probe->add_parameter(i32, "a");
        auto* b = probe->add_parameter(i32, "b");
        BasicBlock* entry = probe->add_block("entry");
        BasicBlock* yes = probe->add_block("yes");
        BasicBlock* no = probe->add_block("no");
        IRBuilder builder(types);
        builder.set_insert_point(entry);
        auto* sum = builder.create_add(a, b, "sum");
        auto* cmp = builder.create_icmp(krc::ir::ICmpPredicate::Ne, sum,
                                        module.constant_int(i32, 0));
        builder.create_cond_br(cmp, yes, no);
        builder.set_insert_point(yes);
        builder.create_ret(module.constant_int(i32, 1));
        builder.set_insert_point(no);
        builder.create_ret(module.constant_int(i32, 0));

        const Emitted emitted = emit_assembly(module);
        REQUIRE_MESSAGE(emitted.ok, emitted.error);
        const auto proposed = proposed_caller_colours(*probe);
        const auto colour = proposed.find(sum);
        REQUIRE(colour != proposed.end());
        REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
        const std::string home = "r" + std::to_string(colour->second);
        CHECK(emitted.text.find("cmp " + home + ", r0") != std::string::npos);
        CHECK(emitted.text.find("mov r6, " + home) == std::string::npos);
    }

    // Store: `st [r7], home` instead of `mov r6, home; st [r7], r6`.
    {
        Function* probe = module.add_function(
            "store", types.function_type(i32, {pointer, i32, i32}),
            Linkage::External);
        auto* out = probe->add_parameter(pointer, "out");
        auto* a = probe->add_parameter(i32, "a");
        auto* b = probe->add_parameter(i32, "b");
        BasicBlock* entry = probe->add_block("entry");
        IRBuilder builder(types);
        builder.set_insert_point(entry);
        auto* sum = builder.create_add(a, b, "sum");
        builder.create_store(sum, out);
        builder.create_ret(module.constant_int(i32, 0));

        const Emitted emitted = emit_assembly(module);
        REQUIRE_MESSAGE(emitted.ok, emitted.error);
        const auto proposed = proposed_caller_colours(*probe);
        const auto colour = proposed.find(sum);
        REQUIRE(colour != proposed.end());
        REQUIRE((colour->second == 2 || colour->second == 4 || colour->second == 5));
        const std::string home = "r" + std::to_string(colour->second);
        CHECK(emitted.text.find("st [r7], " + home) != std::string::npos);
        CHECK(emitted.text.find("mov r6, " + home) == std::string::npos);
    }
}

// Observation #4: a store GEP separated from its store by safe work still names
// the base home's displacement directly. The base is a multi-use pointer cast
// that earns a home from the two direct stores; a load between the GEP and the
// first store must not stop the fold.
TEST_CASE("KR232 folds a separated store GEP through a base home") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i8 = types.int_type(8);
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    const TypePtr byte_pointer = types.pointer_type(i8);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {pointer, i32}),
        Linkage::External);
    auto* base = probe->add_parameter(pointer, "base");
    auto* value = probe->add_parameter(i32, "value");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* bytes = builder.create(krc::ir::Opcode::BitCast, byte_pointer, {base}, "bytes");
    auto* first = builder.create_gep(
        i8, bytes, {module.constant_int(i32, 4)}, false, "first");
    auto* seen = builder.create_load(i32, bytes, false, 0, "seen");
    builder.create_store(value, first);
    auto* second = builder.create_gep(
        i8, bytes, {module.constant_int(i32, 8)}, false, "second");
    builder.create_store(module.constant_int(i32, 0), second);
    builder.create_ret(seen);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(has_line_with(emitted.text, "st ", "+4]"));
    CHECK(has_line_with(emitted.text, "st ", "+8]"));
    CHECK(emitted.text.find("add ") == std::string::npos);
}

// Observation #4: when the base is a no-home value left in R6 by the
// immediately preceding load, the store addresses through R6 instead of
// copying it to R7 and adding there.
TEST_CASE("KR232 folds a store GEP whose base is in the value scratch") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i8 = types.int_type(8);
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    const TypePtr byte_pointer = types.pointer_type(i8);
    Function* probe = module.add_function(
        "probe", types.function_type(types.void_type(), {types.pointer_type(pointer)}),
        Linkage::External);
    auto* slot = probe->add_parameter(types.pointer_type(pointer), "slot");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* raw = builder.create_load(pointer, slot, false, 0, "raw");
    auto* bytes = builder.create(krc::ir::Opcode::BitCast, byte_pointer, {raw}, "bytes");
    auto* member = builder.create_gep(
        i8, bytes, {module.constant_int(i32, 8)}, false, "member");
    builder.create_store(module.constant_int(i32, 0), member);
    builder.create_ret();

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("st [r6+8], r0") != std::string::npos);
    CHECK(emitted.text.find("mov r7, r6") == std::string::npos);
    CHECK_FALSE(has_line_with(emitted.text, "add ", "#8"));
}

// Observation #4: a load GEP separated from its load by a store can still fold
// through a base home as long as the store does not overwrite that home.
TEST_CASE("KR232 folds a separated load GEP through a base home") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i8 = types.int_type(8);
    const TypePtr i32 = types.int_type(32);
    const TypePtr pointer = types.pointer_type(i32);
    const TypePtr byte_pointer = types.pointer_type(i8);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {pointer, i32}),
        Linkage::External);
    auto* base = probe->add_parameter(pointer, "base");
    auto* value = probe->add_parameter(i32, "value");
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* bytes = builder.create(krc::ir::Opcode::BitCast, byte_pointer, {base}, "bytes");
    auto* element = builder.create_gep(
        i8, bytes, {module.constant_int(i32, 4)}, false, "element");
    builder.create_store(value, bytes);
    auto* loaded = builder.create_load(i32, element, false, 0, "loaded");
    auto* second = builder.create_gep(
        i8, bytes, {module.constant_int(i32, 8)}, false, "second");
    builder.create_store(module.constant_int(i32, 0), second);
    builder.create_ret(loaded);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(has_direct_load(emitted.text, "ld ", "+4]"));
    CHECK_FALSE(has_line_with(emitted.text, "add ", "#4"));
}

// Observation #4: the call result and its pointer identity casts share R2, so
// the call returns straight into the node home and the debug-home store reads
// R2 with no `mov r4, r2` / `mov r12, r4` pair.
TEST_CASE("KR232 keeps a pointer call result and its identity casts in R2") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i8 = types.int_type(8);
    const TypePtr i32 = types.int_type(32);
    const TypePtr node = types.pointer_type(i32);
    const TypePtr bytes_pointer = types.pointer_type(i8);
    Function* allocator = module.add_function(
        "malloc", types.function_type(bytes_pointer, {i32}), Linkage::External);
    allocator->declaration = true;
    Function* probe = module.add_function(
        "probe", types.function_type(types.void_type(), {}), Linkage::External);
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* raw = builder.create_call(
        allocator, {module.constant_int(i32, 12)}, bytes_pointer, "raw");
    auto* node_value =
        builder.create(krc::ir::Opcode::BitCast, node, {raw}, "node");
    auto* bytes = builder.create(krc::ir::Opcode::BitCast, bytes_pointer,
                                 {node_value}, "bytes");
    auto* slot = builder.create_alloca(node, 0, "n.addr");
    builder.create_store(node_value, slot);
    auto* first = builder.create_gep(
        i8, bytes, {module.constant_int(i32, 0)}, false, "first");
    builder.create_store(module.constant_int(i32, 0), first);
    auto* second = builder.create_gep(
        i8, bytes, {module.constant_int(i32, 4)}, false, "second");
    builder.create_store(module.constant_int(i32, 0), second);
    builder.create_ret();

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("call malloc") != std::string::npos);
    CHECK(emitted.text.find("st [r2], r0") != std::string::npos);
    CHECK(emitted.text.find("st [r2+4], r0") != std::string::npos);
    CHECK_FALSE(has_line_with(emitted.text, "mov ", ", r2"));
    CHECK(emitted.text.find("add ") == std::string::npos);
}

// Observation #5: the trace layout puts one CondBr successor next, so the
// emitter produces a single conditional branch instead of `b<cond> T; bra F`.
TEST_CASE("KR232 lays out blocks so a conditional branch falls through") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* a = probe->add_parameter(i32, "a");
    BasicBlock* entry = probe->add_block("entry");
    BasicBlock* cond = probe->add_block("cond");
    BasicBlock* filler = probe->add_block("filler");
    BasicBlock* then_block = probe->add_block("then");
    BasicBlock* else_block = probe->add_block("else");
    BasicBlock* end = probe->add_block("end");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    builder.create_add(a, module.constant_int(i32, 1), "entry_marker");
    builder.create_br(cond);
    builder.set_insert_point(cond);
    auto* condition =
        builder.create_icmp(krc::ir::ICmpPredicate::Ne, a, module.constant_int(i32, 0));
    builder.create_cond_br(condition, then_block, else_block);
    builder.set_insert_point(filler);
    builder.create_add(a, module.constant_int(i32, 2), "filler_marker");
    builder.create_br(end);
    builder.set_insert_point(then_block);
    builder.create_add(a, module.constant_int(i32, 3), "then_marker");
    builder.create_br(end);
    builder.set_insert_point(else_block);
    builder.create_add(a, module.constant_int(i32, 4), "else_marker");
    builder.create_br(end);
    builder.set_insert_point(end);
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK_FALSE(has_conditional_then_bra(emitted.text));
    const auto then_at = emitted.text.find(".Lf0_bb3:");
    const auto filler_at = emitted.text.find(".Lf0_bb2:");
    const auto else_at = emitted.text.find(".Lf0_bb4:");
    REQUIRE(then_at != std::string::npos);
    REQUIRE(filler_at != std::string::npos);
    REQUIRE(else_at != std::string::npos);
    CHECK(then_at < filler_at);
    CHECK(then_at < else_at);
}

TEST_CASE("kr232 quotes a conversion-operator display name in .debug_function") {
    Module module(krc::target::TargetId::Kr232);
    const auto i32 = module.types().int_type(32);
    auto* function = module.add_function(
        "Box_operator_int", module.types().function_type(i32, {}),
        Linkage::External);
    function->debug_name = "Box::operator int";
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    // The display name is one quoted field; the symbol, frame and type follow as
    // bare fields, so the KR232 assembler's `.debug_function` parse sees one name.
    CHECK(emitted.text.find(
              ".debug_function \"Box::operator int\" Box_operator_int ") !=
          std::string::npos);
    // Plain display names keep their historical unquoted spelling.
    CHECK(emitted.text.find("Box_operator_int \"Box::operator int\"") ==
          std::string::npos);
    const auto frames = debug_function_frames(emitted.text);
    CHECK(frames.count("Box_operator_int") == 1u);
}

TEST_CASE("KR232 folds safe base updates into auto-increment addressing") {
    const auto folds = [](std::string_view input) {
        return krc::backend::fold_auto_increment_addresses(input);
    };

    const auto post_load = folds(
        "  ld r2, [r4]\n"
        "  add r4, #4\n"
        "  add r5, #1\n"
        "  ret\n");
    CHECK(post_load.find("  ld r2, [r4]+\n") != std::string::npos);
    CHECK(post_load.find("add r4, #4") == std::string::npos);
    CHECK(post_load.find("add r5, #1") != std::string::npos);

    const auto post_byte_store = folds(
        "  stb [r4], r2\n"
        "  add r4, #1\n"
        "  sub r5, #1\n");
    CHECK(post_byte_store.find("  stb [r4]+, r2\n") != std::string::npos);
    CHECK(post_byte_store.find("add r4, #1") == std::string::npos);

    const auto pre_word_load = folds(
        "  sub r4, #4\n"
        "  ld r2, [r4]\n"
        "  add r5, #1\n");
    CHECK(pre_word_load.find("  ld r2, -[r4]\n") != std::string::npos);
    CHECK(pre_word_load.find("sub r4, #4") == std::string::npos);

    const auto pre_byte_store = folds(
        "  sub r4, #1\n"
        "  stb [r4], r2\n"
        "  add r5, #1\n");
    CHECK(pre_byte_store.find("  stb -[r4], r2\n") != std::string::npos);
    CHECK(pre_byte_store.find("sub r4, #1") == std::string::npos);
    // Do not match an access a second time after rewriting it as pre-decrement.
    const auto pre_then_post_base = folds(
        "  sub r4, #4\n"
        "  ld r2, [r4]\n"
        "  add r4, #4\n"
        "  ld r3, [r4]\n"
        "  add r5, #1\n");
    CHECK(pre_then_post_base.find("  ld r2, -[r4]\n") != std::string::npos);
    CHECK(pre_then_post_base.find("  add r4, #4\n") != std::string::npos);
    CHECK(pre_then_post_base.find("  ld r3, [r4]\n") != std::string::npos);
    CHECK(pre_then_post_base.find("ld r2, [r4]+") == std::string::npos);

    // The update's step must match the access width.
    CHECK(folds("  ld r2, [r4]\n  add r4, #2\n  add r5, #1\n")
              .find("ld r2, [r4]") != std::string::npos);
    // Same-register loads/stores, displaced addresses and halfwords have no
    // safe compact auto-increment form here.
    CHECK(folds("  ld r4, [r4]\n  add r4, #4\n  add r5, #1\n")
              .find("add r4, #4") != std::string::npos);
    CHECK(folds("  ld r2, [r4+4]\n  add r4, #4\n  add r5, #1\n")
              .find("add r4, #4") != std::string::npos);
    CHECK(folds("  ldhu r2, [r4]\n  add r4, #2\n  add r5, #1\n")
              .find("add r4, #2") != std::string::npos);
    // The backend's address scratch cannot become the updated base.
    CHECK(folds("  ld r2, [r7]\n  add r7, #4\n  add r5, #1\n")
              .find("add r7, #4") != std::string::npos);
    // A source-line boundary between the access and update is not crossed.
    CHECK(folds("  ld r2, [r4]\n  .debug_line f 2\n  add r4, #4\n  add r5, #1\n")
              .find("add r4, #4") != std::string::npos);
    // Removing the update must not discard flags that are read next.
    CHECK(folds("  ld r2, [r4]\n  add r4, #4\n  bne .Lnext\n")
              .find("add r4, #4") != std::string::npos);
    CHECK(folds("  ld r2, [r4]\n  add r4, #4\n  seteq r2\n")
              .find("add r4, #4") != std::string::npos);
    CHECK(folds("  sub r4, #4\n  ld r2, [r4]\n  bne .Lnext\n")
              .find("sub r4, #4") != std::string::npos);
}
