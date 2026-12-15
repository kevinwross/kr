#include "test_framework.h"

#include <cstdint>
#include <string>
#include <utility>

#include "krdbg/disassembly.h"

namespace {

krdbg::FunctionInfo make_function(std::string name, std::uint64_t begin,
                                  std::uint64_t end) {
    krdbg::FunctionInfo function;
    function.name = std::move(name);
    function.begin = begin;
    function.end = end;
    return function;
}

krdbg::VariableInfo make_frame_variable(std::string function, std::string name,
                                        std::int64_t offset) {
    krdbg::VariableInfo variable;
    variable.function = std::move(function);
    variable.name = std::move(name);
    variable.location.kind = krdbg::LocationKind::FrameOffset;
    variable.location.frame_offset = offset;
    variable.flags = krdbg::VariableLocal;
    return variable;
}

krdbg::InstructionView instruction(std::uint64_t address) {
    krdbg::InstructionView view;
    view.address = address;
    view.length = 3;
    return view;
}

}  // namespace

KRDBG_TEST(disassembly_labels_function_entries_and_symbols) {
    krdbg::DebugInfo info;
    info.functions.push_back(make_function("main", 0x1000, 0x1100));
    info.symbols.push_back({"frame_buffer", 0x4000, 4, krdbg::kInvalidType});

    auto call = instruction(0x2000);
    call.has_target = true;
    call.target = 0x1000;
    CHECK_EQ(krdbg::instruction_comment(info, call), "main");

    auto interior = instruction(0x2000);
    interior.has_target = true;
    interior.target = 0x1020;
    CHECK_EQ(krdbg::instruction_comment(info, interior), "main+0x20");

    auto same_function = instruction(0x1010);
    same_function.has_target = true;
    same_function.target = 0x1020;
    CHECK(krdbg::instruction_comment(info, same_function).empty());

    auto global = instruction(0x1010);
    global.has_constant = true;
    global.constant = 0x4000;
    CHECK_EQ(krdbg::instruction_comment(info, global), "frame_buffer");

    auto unknown = instruction(0x1010);
    unknown.has_constant = true;
    unknown.constant = 0x5000;
    CHECK(krdbg::instruction_comment(info, unknown).empty());
}

KRDBG_TEST(disassembly_labels_frame_slots_only_when_unambiguous) {
    krdbg::DebugInfo info;
    info.functions.push_back(make_function("main", 0x1000, 0x1100));
    info.variables.push_back(make_frame_variable("main", "person", -16));
    info.variables.push_back(make_frame_variable("main", "total", -20));

    auto local = instruction(0x1010);
    local.has_frame_offset = true;
    local.frame_offset = -16;
    CHECK_EQ(krdbg::instruction_comment(info, local), "person");

    auto other = instruction(0x1010);
    other.has_frame_offset = true;
    other.frame_offset = -20;
    CHECK_EQ(krdbg::instruction_comment(info, other), "total");

    auto outside = instruction(0x2000);
    outside.has_frame_offset = true;
    outside.frame_offset = -16;
    CHECK(krdbg::instruction_comment(info, outside).empty());

    auto missing = instruction(0x1010);
    missing.has_frame_offset = true;
    missing.frame_offset = -24;
    CHECK(krdbg::instruction_comment(info, missing).empty());

    info.variables.push_back(make_frame_variable("main", "shadow", -16));
    CHECK(krdbg::instruction_comment(info, local).empty());

    info.variables.pop_back();
    info.variables.back().flags |= krdbg::VariableSlotUnusable;
    CHECK(krdbg::instruction_comment(info, other).empty());
}

// A weak runtime stub merged with a strong definition can leave one F range
// spanning user functions. Frame and target resolution must use the innermost
// function, and an interior address of the broad range cannot be attributed.
KRDBG_TEST(disassembly_resolves_overlapping_functions_to_the_innermost) {
    krdbg::DebugInfo info;
    info.functions.push_back(make_function("__krc_run_atexit", 0x1000, 0x2000));
    info.functions.push_back(make_function("inner", 0x1100, 0x1200));
    info.variables.push_back(make_frame_variable("inner", "this", 8));

    auto local = instruction(0x1110);
    local.has_frame_offset = true;
    local.frame_offset = 8;
    CHECK_EQ(krdbg::instruction_comment(info, local), "this");

    auto call = instruction(0x1110);
    call.has_target = true;
    call.target = 0x1100;
    CHECK_EQ(krdbg::instruction_comment(info, call), "inner");

    // An interior address of an overlapping range belongs to whichever strong
    // function the payload failed to record.
    auto ambiguous = instruction(0x1110);
    ambiguous.has_target = true;
    ambiguous.target = 0x1300;
    CHECK(krdbg::instruction_comment(info, ambiguous).empty());

    // A function-end target (the `.ret` label the F range excludes) is inside
    // the broad range too; it stays unlabelled.
    auto boundary = instruction(0x1110);
    boundary.has_target = true;
    boundary.target = 0x1200;
    CHECK(krdbg::instruction_comment(info, boundary).empty());
}

KRDBG_TEST(disassembly_member_access_names_unique_fields) {
    krdbg::DebugInfo info;
    krdbg::TypeInfo integer;
    integer.name = "i32";
    integer.size = 4;
    integer.kind = krdbg::TypeKind::Builtin;
    info.types.push_back(integer);  // 0
    krdbg::TypeInfo node;
    node.name = "Node";
    node.size = 12;
    node.kind = krdbg::TypeKind::Struct;
    node.members = {{"value", 0, 0}, {"prev", 2, 4}, {"next", 2, 8}};
    info.types.push_back(node);  // 1
    krdbg::TypeInfo node_pointer;
    node_pointer.name = "ptr<Node>";
    node_pointer.size = 4;
    node_pointer.kind = krdbg::TypeKind::Pointer;
    node_pointer.element = 1;
    info.types.push_back(node_pointer);  // 2
    krdbg::TypeInfo derived;
    derived.name = "Derived";
    derived.size = 12;
    derived.kind = krdbg::TypeKind::Struct;
    derived.base = 1;
    derived.members = {{"base.value", 0, 0},
                       {"base.prev", 2, 4},
                       {"base.next", 2, 8}};
    info.types.push_back(derived);  // 3
    krdbg::TypeInfo either;
    either.name = "Either";
    either.size = 4;
    either.kind = krdbg::TypeKind::Union;
    either.members = {{"as_int", 0, 0}, {"as_float", 0, 0}};
    info.types.push_back(either);  // 4
    for (std::size_t index = 0; index < info.types.size(); ++index) {
        info.type_by_name.emplace(info.types[index].name,
                                  static_cast<krdbg::TypeId>(index));
    }

    const auto value = krdbg::member_access(info, "node", 1, true, 0);
    CHECK_EQ(value.comment, "node->value");
    CHECK_EQ(value.type, krdbg::TypeId{0});

    const auto next = krdbg::member_access(info, "node", 1, true, 8);
    CHECK_EQ(next.comment, "node->next");
    CHECK_EQ(next.type, krdbg::TypeId{2});

    const auto aggregate = krdbg::member_access(info, "point", 1, false, 4);
    CHECK_EQ(aggregate.comment, "point.prev");

    // Inherited members flattened as `base.next` render as the source name.
    const auto inherited = krdbg::member_access(info, "this", 3, true, 8);
    CHECK_EQ(inherited.comment, "this->next");
    CHECK_EQ(inherited.type, krdbg::TypeId{2});

    CHECK(krdbg::member_access(info, "node", 1, true, 16).comment.empty());
    CHECK(krdbg::member_access(info, "", 1, true, 0).comment.empty());
    CHECK(krdbg::member_access(info, "p", 0, true, 0).comment.empty());
    CHECK(krdbg::member_access(info, "either", 4, false, 0).comment.empty());
}

KRDBG_TEST(disassembly_emits_the_adapter_member_expression) {
    krdbg::DebugInfo info;
    auto view = instruction(0x1010);
    view.member = "node->next";
    CHECK_EQ(krdbg::instruction_comment(info, view), "node->next");
}
