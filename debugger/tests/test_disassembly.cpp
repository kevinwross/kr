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
