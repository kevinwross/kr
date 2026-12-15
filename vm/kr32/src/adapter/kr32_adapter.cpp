#include "kr32_adapter.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "krdbg/disassembly.h"
#include "krdbg/guest_display.h"
#include "krdbg/kdbg.h"
#include "krdbg/sleep_gate.h"
#include "kr32/container/container.h"
#include "kr32/core/devices.h"
#include "kr32/core/machine.h"
#include "kr32/dis/disassembler.h"
#include "kr32/isa/encoding.h"
#include "kr32/os/bootinfo.h"
#include "kr32/vm/display_bridge.h"
#include "kr32/vm/host.h"
#include "kr32/vm/memory_bridge.h"

#include <krcm/display/text_display.h>

#include "debug_info_util.h"

namespace krdbg::kr32adapter {
namespace {

constexpr std::uint32_t kContextId = 1;

// KR32OS memory constants (vm/kr32/kr32os/kernel/memory_map.h and
// user_memory.h). The BIOS/kernel stack tops out at 1 MiB, the kernel bump heap
// window is 3-4 MiB, and a user process's guarded stack sits just below the top
// of the low 4 MiB virtual window.
constexpr std::uint32_t kOsStackTop = 0x0010'0000;
constexpr std::uint32_t kOsHeapStart = 0x0030'0000;
constexpr std::uint32_t kOsHeapEnd = 0x003F'0000;
constexpr std::uint32_t kOsUserStackFirst = 0x07E0'1000;
constexpr std::uint32_t kOsUserStackTop = 0x07F0'0000;

std::vector<std::uint8_t> read_file(const std::string& path, std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open " + path;
        return {};
    }
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(input)),
                                     std::istreambuf_iterator<char>());
}

void resolve_sources(DebugInfo& info, const std::string& image_path,
                     const std::vector<std::string>& roots) {
    const std::filesystem::path image_directory =
        std::filesystem::path(image_path).parent_path();
    for (SourceFile& source : info.sources) {
        const std::filesystem::path original(source.path);
        if (original.is_absolute() &&
            std::filesystem::exists(original)) {
            continue;
        }
        std::filesystem::path found;
        const std::filesystem::path beside_image = image_directory / original;
        if (std::filesystem::exists(beside_image)) {
            found = beside_image;
        } else {
            for (const std::string& root : roots) {
                const std::filesystem::path candidate =
                    std::filesystem::path(root) / original;
                if (std::filesystem::exists(candidate)) {
                    found = candidate;
                    break;
                }
            }
        }
        if (!found.empty()) {
            std::error_code code;
            const std::filesystem::path absolute =
                std::filesystem::absolute(found, code);
            source.path = code ? found.lexically_normal().string()
                               : absolute.lexically_normal().string();
        }
    }
}

std::vector<RawFrame> unwind_with(const DebugInfo& info,
                                  const kr32::core::Machine& machine) {
    std::vector<RawFrame> frames;
    std::uint32_t pc = machine.pc();
    std::uint32_t frame_pointer = machine.reg(7);
    for (int depth = 0; depth < 64; ++depth) {
        const FunctionInfo* function = detail::find_function(info, pc);
        if (function == nullptr) {
            break;
        }
        frames.push_back(RawFrame{pc, frame_pointer});
        std::uint32_t saved_frame = 0;
        std::uint32_t return_pc = 0;
        if (!machine.read32(frame_pointer + function->frame, saved_frame) ||
            !machine.read32(frame_pointer + function->frame + 4, return_pc) ||
            return_pc == 0) {
            break;
        }
        pc = return_pc;
        frame_pointer = saved_frame;
    }
    return frames;
}

std::string disassembly_mnemonic(const std::string& line, std::string& operands,
                                 std::size_t& words) {
    words = 0;
    const std::size_t colon = line.find(':');
    std::string rest = colon == std::string::npos ? line : line.substr(colon + 1);
    std::istringstream stream(rest);
    std::vector<std::string> tokens;
    std::string token;
    while (stream >> token) {
        tokens.push_back(token);
    }
    std::size_t index = 0;
    const auto is_hex_byte = [](std::string_view value) {
        return value.size() == 8 &&
               std::all_of(value.begin(), value.end(), [](char ch) {
                   return std::isxdigit(static_cast<unsigned char>(ch)) != 0;
               });
    };
    while (index < tokens.size() && is_hex_byte(tokens[index])) {
        ++index;
        ++words;
    }
    if (index >= tokens.size()) {
        return {};
    }
    std::string mnemonic = tokens[index++];
    operands.clear();
    for (; index < tokens.size(); ++index) {
        if (!operands.empty()) {
            operands.push_back(' ');
        }
        operands += tokens[index];
    }
    return mnemonic;
}

// ---- memory-usage spans -----------------------------------------------------
//
// The State panel's MEMORY group describes the loaded program's memory. Each
// span is one kind of image section plus the machine's stack and device windows.
// The section flags say which kind; `reserved` is the address range the image
// fixes for that kind and `used` is how many bytes the loader placed in it, so
// the gap between two sections of one kind reads as unused instead of being
// counted twice.

// One allocated section of a loaded image, kept so the memory summary can report
// the program's spans. The loader has already copied the bytes into the machine;
// this is only the addressing metadata.
struct LoadedSection {
    std::string name;
    std::uint32_t base = 0;
    std::uint32_t size = 0;
    bool writable = false;
    bool executable = false;
    bool bss = false;
};

struct LoadedImageSections {
    // Empty for a standalone image; "kernel"/"bios" when an OS pair was loaded
    // into one machine, so each span names the image it belongs to.
    std::string label;
    std::vector<LoadedSection> sections;
};

LoadedImageSections collect_sections(const kr32::container::Image& image,
                                     std::string label) {
    LoadedImageSections result;
    result.label = std::move(label);
    for (const kr32::container::Section& section : image.sections) {
        // `.tls` is a template the loader captures for the thread control block
        // instead of mapping at its address, so it is not a memory span.
        if (section.name == ".tls" ||
            (section.flags & kr32::container::Alloc) == 0 || section.size == 0) {
            continue;
        }
        LoadedSection loaded;
        loaded.name = section.name;
        loaded.base = section.address;
        loaded.size = section.size;
        loaded.writable = (section.flags & kr32::container::Write) != 0;
        loaded.executable = (section.flags & kr32::container::Execute) != 0;
        loaded.bss = section.type == kr32::container::SectionType::Bss;
        result.sections.push_back(std::move(loaded));
    }
    return result;
}

struct SpanGroup {
    MemoryRole role;
    const char* name;
    std::uint64_t base = ~std::uint64_t{0};
    std::uint64_t end = 0;
    std::uint64_t used = 0;
};

void append_image_spans(std::vector<MemorySpan>& spans,
                        const LoadedImageSections& image) {
    SpanGroup groups[] = {
        {MemoryRole::Code, "code"},
        {MemoryRole::Data, "rodata"},
        {MemoryRole::Data, "data"},
        {MemoryRole::Data, "bss"},
    };
    for (const LoadedSection& section : image.sections) {
        SpanGroup* group = nullptr;
        if (section.executable) {
            group = &groups[0];
        } else if (section.bss) {
            group = &groups[3];
        } else if (section.writable) {
            group = &groups[2];
        } else {
            group = &groups[1];
        }
        const std::uint64_t base = section.base;
        group->base = std::min(group->base, base);
        group->end = std::max(group->end, base + section.size);
        group->used += section.size;
    }
    for (const SpanGroup& group : groups) {
        if (group.base == ~std::uint64_t{0}) {
            continue;
        }
        MemorySpan span;
        span.role = group.role;
        span.name = group.name;
        if (!image.label.empty()) {
            span.name = image.label + " " + span.name;
        }
        span.base = group.base;
        span.reserved = group.end - group.base;
        span.used = group.used;
        span.used_known = true;
        spans.push_back(std::move(span));
    }
}

// ---- Member-field decoration -------------------------------------------------
//
// A KR32 instruction reaches a struct field either through a constant
// displacement on a pointer register (`LOAD R0, [R8 + 8]`) or through an address
// register formed by ADD/LEA (`ADD R15, R8, #8; LOAD R15, [R15]`). The object
// code carries no source type, so provenance comes from the debug payload: a
// frame slot names a pointer or aggregate variable, and a constant displacement
// selects a member of the type that variable names. A value loaded from a
// pointer-typed member or computed from a pointer keeps its expression, which
// lets chains such as `this->tail_->next` resolve.
//
// The analysis is deliberately conservative: an unknown register, a base type
// without members, an ambiguous offset, an indirect branch or a disagreement at
// a control-flow join leaves the access undecorated.

struct MemberProvenance {
    enum class Kind { Unknown, Pointer, MemberAddress, FrameAddress };
    Kind kind = Kind::Unknown;
    // Pointer: the aggregate the value points at. Address kinds: the type of the
    // object whose address the register holds.
    TypeId type = kInvalidType;
    std::string expression;       // "this", "node", "this->tail_"
    // FrameAddress only: the frame slot the address names.
    std::int64_t frame_offset = 0;
};

bool same_member_provenance(const MemberProvenance& left,
                            const MemberProvenance& right) {
    return left.kind == right.kind && left.type == right.type &&
           left.expression == right.expression &&
           left.frame_offset == right.frame_offset;
}

MemberProvenance make_member_pointer(std::string expression, TypeId pointee) {
    MemberProvenance provenance;
    provenance.kind = MemberProvenance::Kind::Pointer;
    provenance.type = pointee;
    provenance.expression = std::move(expression);
    return provenance;
}

MemberProvenance make_member_address(MemberProvenance::Kind kind,
                                     std::string expression, TypeId type,
                                     std::int64_t frame_offset = 0) {
    MemberProvenance provenance;
    provenance.kind = kind;
    provenance.type = type;
    provenance.expression = std::move(expression);
    provenance.frame_offset = frame_offset;
    return provenance;
}

using MemberRegisters =
    std::array<MemberProvenance, kr32::isa::kRegisterCount>;

struct MemberState {
    MemberRegisters registers{};
    // Registers in one group hold the same value; a frame store that names the
    // value's type reaches every copy. Groups are per basic block so a merge
    // never aliases registers from different paths.
    std::array<int, kr32::isa::kRegisterCount> groups{};
    int next_group = static_cast<int>(kr32::isa::kRegisterCount);
    // Frame-slot provenance for compiler temporaries that hold an address, such
    // as the spill of `&node->prev` before a store. Cleared at block boundaries
    // and whenever a store/call could alias the frame, so a slot is only used
    // when its most recent writer in this block is known.
    std::unordered_map<std::int64_t, MemberProvenance> slots;

    MemberState() {
        for (std::size_t index = 0; index < groups.size(); ++index) {
            groups[index] = static_cast<int>(index);
        }
    }
};

MemberState member_state_from(const MemberRegisters& registers) {
    MemberState state;
    state.registers = registers;
    return state;
}

bool same_member_registers(const MemberRegisters& left,
                           const MemberRegisters& right) {
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (!same_member_provenance(left[index], right[index])) {
            return false;
        }
    }
    return true;
}

MemberRegisters meet_member_registers(const MemberRegisters& left,
                                      const MemberRegisters& right) {
    MemberRegisters merged;
    for (std::size_t index = 0; index < merged.size(); ++index) {
        merged[index] = same_member_provenance(left[index], right[index])
                            ? left[index]
                            : MemberProvenance{};
    }
    return merged;
}

const TypeInfo* member_type_info(const DebugInfo& info, TypeId type) {
    return type < info.types.size() ? &info.types[type] : nullptr;
}

bool member_is_aggregate(const DebugInfo& info, TypeId type) {
    const TypeInfo* definition = member_type_info(info, type);
    return definition != nullptr &&
           (definition->kind == TypeKind::Struct ||
            definition->kind == TypeKind::Union);
}

// The aggregate a pointer type points at, or kInvalidType for a non-pointer or
// a pointer to something without members.
TypeId member_aggregate_pointee(const DebugInfo& info, TypeId pointer_type) {
    const TypeInfo* pointer = member_type_info(info, pointer_type);
    if (pointer == nullptr || pointer->kind != TypeKind::Pointer) {
        return kInvalidType;
    }
    return member_is_aggregate(info, pointer->element) ? pointer->element
                                                       : kInvalidType;
}

MemberProvenance member_loaded_pointer(const DebugInfo& info,
                                       const std::string& expression,
                                       TypeId stored_type) {
    const TypeId pointee = member_aggregate_pointee(info, stored_type);
    if (pointee == kInvalidType) {
        return {};
    }
    return make_member_pointer(expression, pointee);
}

struct MemberFrameVariable {
    std::string name;
    TypeId type = kInvalidType;
};

// A frame slot's variable, only when exactly one name/type owns the offset.
bool member_frame_variable(const DebugInfo& info, std::string_view function,
                           std::int64_t offset, MemberFrameVariable& out) {
    bool found = false;
    for (const VariableInfo& variable : info.variables) {
        if (variable.function != function || variable.name.empty() ||
            variable.location.kind != LocationKind::FrameOffset ||
            variable.location.frame_offset != offset ||
            (variable.flags & VariableSlotUnusable) != 0) {
            continue;
        }
        if (found &&
            (out.name != variable.name || out.type != variable.type)) {
            return false;
        }
        out.name = variable.name;
        out.type = variable.type;
        found = true;
    }
    return found;
}

void member_define(MemberState& state, std::uint8_t reg,
                   MemberProvenance value) {
    if (reg >= state.registers.size()) {
        return;
    }
    state.groups[reg] = state.next_group++;
    state.registers[reg] = std::move(value);
}

void member_copy(MemberState& state, std::uint8_t dest, std::uint8_t source) {
    if (dest >= state.registers.size() || source >= state.registers.size()) {
        return;
    }
    state.groups[dest] = state.groups[source];
    state.registers[dest] = state.registers[source];
}

// A store through a named pointer slot teaches every copy of the stored value
// what it points at (`MOV R13, R0; STORE [R7+16], R0` makes R13 the node).
void member_assign_group(MemberState& state, int group,
                         const MemberProvenance& value) {
    bool conflict = false;
    for (std::size_t index = 0; index < state.registers.size(); ++index) {
        if (state.groups[index] == group &&
            state.registers[index].kind != MemberProvenance::Kind::Unknown &&
            !same_member_provenance(state.registers[index], value)) {
            conflict = true;
        }
    }
    for (std::size_t index = 0; index < state.registers.size(); ++index) {
        if (state.groups[index] == group) {
            state.registers[index] =
                conflict ? MemberProvenance{} : value;
        }
    }
}

void member_clobber_caller_saved(MemberState& state) {
    for (std::uint8_t reg = 0; reg <= 6; ++reg) {
        member_define(state, reg, {});
    }
    for (std::uint8_t reg = 12; reg <= 15; ++reg) {
        member_define(state, reg, {});
    }
}

// The branch/call literal convention the KR32 disassembler and decoder use: an
// extension word carries the 32-bit target/offset, otherwise the signed 16-bit
// immediate is sign-extended.
std::int64_t member_immediate(const kr32::isa::Instruction& instruction) {
    return instruction.extension
               ? static_cast<std::int64_t>(
                     static_cast<std::int32_t>(instruction.extension_word))
               : static_cast<std::int64_t>(instruction.immediate);
}

struct MemberAccessResult {
    std::string comment;
    // Provenance of a 32-bit load's result: a pointer when the field holds a
    // pointer to an aggregate.
    MemberProvenance loaded;
};

// Names the value at `[base + displacement]`. `base` is the provenance of the
// base register before the access.
MemberAccessResult member_resolve(const DebugInfo& info,
                                  const MemberProvenance& base,
                                  std::int64_t displacement) {
    MemberAccessResult result;
    if (base.kind == MemberProvenance::Kind::Unknown ||
        base.expression.empty() || displacement < 0) {
        return result;
    }
    switch (base.kind) {
    case MemberProvenance::Kind::Pointer: {
        const MemberAccess access =
            krdbg::member_access(info, base.expression, base.type, true,
                                 static_cast<std::uint32_t>(displacement));
        result.comment = access.comment;
        if (!access.comment.empty()) {
            result.loaded =
                member_loaded_pointer(info, access.comment, access.type);
        }
        return result;
    }
    case MemberProvenance::Kind::MemberAddress: {
        if (displacement == 0) {
            result.comment = base.expression;
            result.loaded = member_loaded_pointer(
                info, base.expression, base.type);
            return result;
        }
        if (member_is_aggregate(info, base.type)) {
            const MemberAccess access =
                krdbg::member_access(info, base.expression, base.type, false,
                                     static_cast<std::uint32_t>(displacement));
            result.comment = access.comment;
            if (!access.comment.empty()) {
                result.loaded =
                    member_loaded_pointer(info, access.comment, access.type);
            }
        }
        return result;
    }
    case MemberProvenance::Kind::FrameAddress: {
        if (displacement == 0) {
            if (member_is_aggregate(info, base.type)) {
                const MemberAccess access = krdbg::member_access(
                    info, base.expression, base.type, false, 0);
                result.comment = access.comment.empty() ? base.expression
                                                        : access.comment;
                if (!access.comment.empty()) {
                    result.loaded =
                        member_loaded_pointer(info, access.comment, access.type);
                }
            } else {
                result.comment = base.expression;
                result.loaded = member_loaded_pointer(
                    info, base.expression, base.type);
            }
            return result;
        }
        if (member_is_aggregate(info, base.type)) {
            const MemberAccess access =
                krdbg::member_access(info, base.expression, base.type, false,
                                     static_cast<std::uint32_t>(displacement));
            result.comment = access.comment;
            if (!access.comment.empty()) {
                result.loaded =
                    member_loaded_pointer(info, access.comment, access.type);
            }
        }
        return result;
    }
    default:
        return result;
    }
}

// The provenance of an address formed by adding `offset` to `base`.
MemberProvenance member_advance(const DebugInfo& info,
                                const MemberProvenance& base,
                                std::uint32_t offset) {
    if (base.kind == MemberProvenance::Kind::Pointer) {
        const MemberAccess access = krdbg::member_access(
            info, base.expression, base.type, true, offset);
        if (access.comment.empty()) {
            return {};
        }
        return make_member_address(MemberProvenance::Kind::MemberAddress,
                                   access.comment, access.type);
    }
    if ((base.kind == MemberProvenance::Kind::MemberAddress ||
         base.kind == MemberProvenance::Kind::FrameAddress) &&
        member_is_aggregate(info, base.type)) {
        const MemberAccess access = krdbg::member_access(
            info, base.expression, base.type, false, offset);
        if (access.comment.empty()) {
            return {};
        }
        return make_member_address(MemberProvenance::Kind::MemberAddress,
                                   access.comment, access.type);
    }
    return {};
}

bool member_load_opcode(std::uint8_t opcode) {
    return opcode == 0x01 || opcode == 0x03 || opcode == 0x04 ||
           opcode == 0x05 || opcode == 0x06;
}

bool member_store_opcode(std::uint8_t opcode) {
    return opcode == 0x02 || opcode == 0x07 || opcode == 0x08;
}

bool member_is_candidate(const kr32::isa::Instruction& instruction) {
    if (!member_load_opcode(instruction.opcode) &&
        !member_store_opcode(instruction.opcode)) {
        return false;
    }
    return (instruction.field == 2 || instruction.field == 3) &&
           instruction.rs1 != 7;
}

// Opcodes with state this analysis does not model: trap/return-from-trap and
// the multi-register stack/context forms.
bool member_unsupported(std::uint8_t opcode) {
    switch (opcode) {
    case 0x0A:  // POPFP
    case 0x40:  // INT
    case 0x42:  // IRET
    case 0x44:  // BRK
    case 0x4D:  // PUSHR
    case 0x4E:  // POPR
    case 0x4F:  // PUSHFP
        return true;
    default:
        return false;
    }
}

// Opcodes that never write the GPR file. Framed as a whitelist of no-write
// forms; every other unmodelled instruction defines rd as unknown.
bool member_writes_rd(std::uint8_t opcode) {
    switch (opcode) {
    case 0x29: case 0x38: case 0x39: case 0x3B: case 0x3C:
    case 0x3E: case 0x3F: case 0x41: case 0x43: case 0x45:
    case 0x47: case 0x48: case 0x4A: case 0x4C: case 0x50:
    case 0x51: case 0x52: case 0x53:
        return false;
    default:
        return true;
    }
}

void member_apply(const DebugInfo& info, MemberState& state,
                  const kr32::isa::Instruction& instruction,
                  std::string_view function_identity) {
    const std::uint8_t opcode = instruction.opcode;
    const std::uint8_t rd = instruction.rd;
    const std::uint8_t rs1 = instruction.rs1;
    switch (opcode) {
    case 0x00:  // MOV
        if (instruction.literal) {
            member_define(state, rd, {});
        } else {
            member_copy(state, rd, rs1);
        }
        return;
    case 0x20: {  // ADD (the compiler's pointer + constant-offset form)
        MemberProvenance result;
        if (instruction.literal) {
            const std::int64_t offset = member_immediate(instruction);
            const MemberProvenance& base = state.registers[rs1];
            if (offset == 0) {
                result = base;
            } else if (offset > 0) {
                result = member_advance(
                    info, base, static_cast<std::uint32_t>(offset));
            }
        }
        member_define(state, rd, std::move(result));
        return;
    }
    case 0x09: {  // LEA
        MemberProvenance result;
        if ((instruction.field == 2 || instruction.field == 3) && rs1 == 7) {
            const std::int64_t offset =
                instruction.field == 2 ? 0 : member_immediate(instruction);
            MemberFrameVariable variable;
            if (offset >= 0 &&
                member_frame_variable(info, function_identity, offset,
                                      variable)) {
                result = make_member_address(
                    MemberProvenance::Kind::FrameAddress,
                    std::move(variable.name), variable.type, offset);
            }
        } else if (instruction.field == 2 || instruction.field == 3) {
            const std::int64_t offset =
                instruction.field == 2 ? 0 : member_immediate(instruction);
            if (offset > 0) {
                result = member_advance(
                    info, state.registers[rs1],
                    static_cast<std::uint32_t>(offset));
            }
        }
        member_define(state, rd, std::move(result));
        return;
    }
    case 0x01: case 0x03: case 0x04: case 0x05: case 0x06: {  // LOAD*
        MemberProvenance result;
        if (opcode == 0x01 &&
            (instruction.field == 2 || instruction.field == 3)) {
            const std::int64_t displacement =
                instruction.field == 2 ? 0 : member_immediate(instruction);
            if (rs1 == 7) {
                MemberFrameVariable variable;
                if (displacement >= 0 &&
                    member_frame_variable(info, function_identity, displacement,
                                          variable)) {
                    result = member_loaded_pointer(info, variable.name,
                                                   variable.type);
                }
                if (result.kind == MemberProvenance::Kind::Unknown &&
                    displacement >= 0) {
                    const auto slot = state.slots.find(displacement);
                    if (slot != state.slots.end()) {
                        result = slot->second;
                    }
                }
            } else if (displacement >= 0) {
                result = member_resolve(info, state.registers[rs1],
                                        displacement)
                             .loaded;
            }
        }
        member_define(state, rd, std::move(result));
        return;
    }
    case 0x02: case 0x07: case 0x08: {  // STORE*
        // A 32-bit store into a declared pointer variable names the value the
        // source register holds, even when that register was copied earlier.
        // Any direct frame slot also remembers the source's provenance, which
        // keeps a spilled `&node->prev` address usable until a later store or
        // call could alias the frame.
        if (opcode != 0x02 || rs1 != 7 ||
            (instruction.field != 2 && instruction.field != 3)) {
            state.slots.clear();
            return;
        }
        if (rd >= state.registers.size()) {
            state.slots.clear();
            return;
        }
        const std::int64_t displacement =
            instruction.field == 2 ? 0 : member_immediate(instruction);
        if (displacement < 0) {
            state.slots.clear();
            return;
        }
        MemberFrameVariable variable;
        if (member_frame_variable(info, function_identity, displacement,
                                  variable)) {
            const TypeId pointee =
                member_aggregate_pointee(info, variable.type);
            if (pointee != kInvalidType) {
                member_assign_group(
                    state, state.groups[rd],
                    make_member_pointer(variable.name, pointee));
            }
        }
        state.slots[displacement] = state.registers[rd];
        return;
    }
    case 0x38: case 0x39: case 0x3B: case 0x43:  // control flow
    case 0x3C: case 0x3E: case 0x3F:              // PUSH/ADJSP/SETSP
    case 0x29: case 0x45: case 0x48:              // CMP/NOP/FENCE
    case 0x4A: case 0x4C:                         // WRCR/WRSP
    case 0x47:                                    // SC
    case 0x50: case 0x51: case 0x52: case 0x53:  // FP/tile memory
        return;
    case 0x3A:  // CALL
    case 0x41:  // SYSCALL
        member_clobber_caller_saved(state);
        state.slots.clear();
        return;
    case 0x3D:  // POP
        member_define(state, rd, {});
        return;
    default:
        if (member_writes_rd(opcode)) {
            member_define(state, rd, {});
        }
        return;
    }
}

std::string member_row_comment(const DebugInfo& info,
                               const MemberState& state,
                               const kr32::isa::Instruction& instruction) {
    if (!member_is_candidate(instruction) ||
        instruction.rs1 >= state.registers.size()) {
        return {};
    }
    const std::int64_t displacement =
        instruction.field == 2 ? 0 : member_immediate(instruction);
    return member_resolve(info, state.registers[instruction.rs1], displacement)
        .comment;
}

// One decoded instruction of the function being analysed.
struct MemberRow {
    std::uint64_t address = 0;
    std::uint32_t length = 0;
    kr32::isa::Instruction instruction;
};

struct MemberBlock {
    std::size_t begin = 0;  // row indices, [begin, end)
    std::size_t end = 0;
    std::vector<std::size_t> successors;
};

// Decodes the containing function, runs a conservative forward dataflow over
// its basic blocks, and returns the member expression for the instruction at
// `address` from the register state immediately before it.
template <typename Decode>
std::string member_comment_for(const DebugInfo& info, std::uint64_t address,
                               Decode&& decode) {
    const FunctionInfo* function = detail::find_function(info, address);
    if (function == nullptr || function->name.empty() ||
        function->end <= function->begin) {
        return {};
    }

    std::vector<MemberRow> rows;
    std::unordered_map<std::uint64_t, std::size_t> row_index;
    for (std::uint64_t cursor = function->begin; cursor < function->end;) {
        MemberRow row;
        row.address = cursor;
        if (!decode(cursor, row.instruction, row.length) || row.length == 0 ||
            row.length > function->end - cursor) {
            break;
        }
        if (member_unsupported(row.instruction.opcode)) {
            return {};
        }
        row_index.emplace(cursor, rows.size());
        rows.push_back(std::move(row));
        cursor += rows.back().length;
    }
    if (rows.empty()) {
        return {};
    }
    std::size_t current = rows.size();
    for (std::size_t index = 0; index < rows.size(); ++index) {
        if (rows[index].address == address) {
            current = index;
            break;
        }
    }
    if (current == rows.size()) {
        return {};
    }

    // Basic-block leaders: the entry, every branch target and every
    // instruction after a branch/return.
    std::vector<bool> leader(rows.size(), false);
    leader[0] = true;
    for (std::size_t index = 0; index < rows.size(); ++index) {
        const kr32::isa::Instruction& instruction = rows[index].instruction;
        const bool jump = instruction.opcode == 0x38 ||
                          instruction.opcode == 0x39;
        const bool terminator = jump || instruction.opcode == 0x3B ||
                                instruction.opcode == 0x43;
        if (jump) {
            if (!instruction.literal) {
                // An indirect branch has no static successor; do not guess.
                return {};
            }
            const std::uint64_t target =
                static_cast<std::uint64_t>(member_immediate(instruction));
            auto found = row_index.find(target);
            if (found != row_index.end()) {
                leader[found->second] = true;
            } else if (target >= function->begin && target < function->end) {
                // A target inside the function that is not a decoded
                // instruction means the instruction stream was not fully
                // understood; do not annotate from a partial CFG.
                return {};
            }
            // A target outside the function is its out-of-range return/epilogue
            // label (the F range excludes the epilogue) or a tail call; the
            // branch has no successor in the analysed range.
        }
        if (terminator && index + 1 < rows.size()) {
            leader[index + 1] = true;
        }
    }

    std::vector<MemberBlock> blocks;
    std::vector<std::size_t> block_of_row(rows.size(), 0);
    for (std::size_t index = 0; index < rows.size(); ++index) {
        if (index == 0 || leader[index]) {
            blocks.push_back(MemberBlock{index, index, {}});
        }
        block_of_row[index] = blocks.size() - 1;
        blocks.back().end = index + 1;
    }
    const auto add_successor = [&blocks](std::size_t block,
                                         std::size_t target) {
        std::vector<std::size_t>& successors = blocks[block].successors;
        if (std::find(successors.begin(), successors.end(), target) ==
            successors.end()) {
            successors.push_back(target);
        }
    };
    for (std::size_t block = 0; block < blocks.size(); ++block) {
        const kr32::isa::Instruction& last =
            rows[blocks[block].end - 1].instruction;
        if (last.opcode == 0x38 || last.opcode == 0x39) {
            const std::uint64_t target =
                static_cast<std::uint64_t>(member_immediate(last));
            auto found = row_index.find(target);
            if (found != row_index.end()) {
                add_successor(block, block_of_row[found->second]);
            }
        }
        if (last.opcode == 0x3B || last.opcode == 0x43) {
            continue;
        }
        if (last.opcode != 0x38 && blocks[block].end < rows.size()) {
            add_successor(block, block_of_row[blocks[block].end]);
        }
    }

    std::vector<MemberRegisters> block_in(blocks.size());
    std::vector<bool> initialized(blocks.size(), false);
    const std::size_t entry = block_of_row[0];
    initialized[entry] = true;
    std::deque<std::size_t> worklist;
    worklist.push_back(entry);
    std::size_t iterations = 0;
    const std::size_t iteration_limit = blocks.size() * 64 + 64;
    while (!worklist.empty() && iterations++ < iteration_limit) {
        const std::size_t block = worklist.front();
        worklist.pop_front();
        MemberState state = member_state_from(block_in[block]);
        for (std::size_t index = blocks[block].begin;
             index < blocks[block].end; ++index) {
            member_apply(info, state, rows[index].instruction,
                         function->identity());
        }
        for (const std::size_t successor : blocks[block].successors) {
            if (!initialized[successor]) {
                block_in[successor] = state.registers;
                initialized[successor] = true;
                worklist.push_back(successor);
                continue;
            }
            MemberRegisters merged =
                meet_member_registers(block_in[successor], state.registers);
            if (!same_member_registers(merged, block_in[successor])) {
                block_in[successor] = std::move(merged);
                worklist.push_back(successor);
            }
        }
    }
    if (iterations > iteration_limit) {
        return {};
    }

    const std::size_t current_block = block_of_row[current];
    if (!initialized[current_block]) {
        return {};
    }
    MemberState state = member_state_from(block_in[current_block]);
    for (std::size_t index = blocks[current_block].begin; index < current;
         ++index) {
        member_apply(info, state, rows[index].instruction,
                     function->identity());
    }
    return member_row_comment(info, state, rows[current].instruction);
}

// The common display device behind SYS 60. The adapter owns the host state the
// guest's display_* calls act on (krcm::display::TextDisplay), exactly as
// `kr32 vm`'s Host does, and exposes it as the shared krdbg::GuestTextDisplay so
// the debugger's DISPLAY tab renders the cells and forwards keys, text and
// clicks into the same device. kr32 has no second input model, so it binds the
// shared wrapper directly.
class Kr32Target final : public IDebugTarget,
                         public IComPort,
                         public IVideoSource {
public:
    Kr32Target() {
        devices_.attach_machine(machine_);
        machine_.attach_devices(&devices_);
        build_layout();
    }

    ~Kr32Target() override = default;

    const TargetLayout& layout(std::uint32_t) const override { return layout_; }

    std::vector<ContextInfo> contexts() const override {
        ContextInfo context;
        context.id = kContextId;
        context.parent = 0;
        context.kind = ContextKind::Core;
        context.name = "Core 0";
        context.pc = machine_.pc();
        context.current = true;
        return {context};
    }

    bool select_context(std::uint32_t id) override { return id == kContextId; }
    std::uint32_t current_context() const override { return kContextId; }

    StopResult step_instruction() override {
        if (sleep_gate_.wait_slice()) {
            return StopResult{StopKind::Budget, "sleep"};
        }
        const kr32::core::StepResult result = machine_.step();
        StopResult stop = convert(result);
        if (sleep_gate_.waiting()) {
            return StopResult{StopKind::Budget, "sleep"};
        }
        return stop;
    }

    StopResult run(std::uint64_t budget) override {
        // Direct target.run() callers keep the blocking contract; the debugger
        // surface drives step_instruction so a guest sleep yields and repaints.
        for (std::uint64_t i = 0; i < budget; ++i) {
            sleep_gate_.wait_fully();
            const kr32::core::StepResult result = machine_.step();
            StopResult stop = convert(result);
            if (stop.kind != StopKind::Retired) {
                return stop;
            }
            if (sleep_gate_.waiting()) {
                sleep_gate_.wait_fully();
            }
        }
        return StopResult{StopKind::Budget, "instruction budget"};
    }

    bool halted() const override { return machine_.halted(); }
    std::uint64_t pc() const override { return machine_.pc(); }
    bool set_pc(std::uint64_t address) override {
        if (address > 0xFFFF'FFFFU) {
            return false;
        }
        machine_.set_pc(static_cast<std::uint32_t>(address));
        return true;
    }
    std::uint64_t instructions_executed() const override {
        return machine_.ticks();
    }

    bool reset(std::string& error) override {
        if (os_mode_) {
            return load_os_machine(kernel_bytes_, bios_bytes_, error);
        }
        return load_standalone_machine(image_bytes_, error);
    }

    bool read_value(std::string_view group, int index,
                    ScalarValue& value) const override {
        if (group == "gpr") {
            if (index < 0 || index >= 16) {
                return false;
            }
            value = ScalarValue{machine_.reg(static_cast<std::size_t>(index)), 32};
            return true;
        }
        if (group == "core") {
            // pc, sp, ticks, tsp, mctl, ptbr, far -- the CORE register order.
            switch (index) {
            case 0: value = ScalarValue{machine_.pc(), 32}; return true;
            case 1: value = ScalarValue{machine_.sp(), 32}; return true;
            case 2: value = ScalarValue{machine_.ticks(), 64}; return true;
            case 3: value = ScalarValue{machine_.tsp(), 32}; return true;
            case 4: {
                std::uint32_t control = 0;
                if (!machine_.read_control_register(10, control)) return false;
                value = ScalarValue{control, 32};
                return true;
            }
            case 5: {
                std::uint32_t control = 0;
                if (!machine_.read_control_register(8, control)) return false;
                value = ScalarValue{control, 32};
                return true;
            }
            case 6: {
                std::uint32_t control = 0;
                if (!machine_.read_control_register(9, control)) return false;
                value = ScalarValue{control, 32};
                return true;
            }
            default: return false;
            }
        }
        if (group == "flags") {
            if (index < 0 || index >= 6) {
                return false;
            }
            value = ScalarValue{(machine_.flags() >> static_cast<unsigned>(index)) & 1U, 1};
            return true;
        }
        if (group == "fpr") {
            if (index < 0 || index >= 16) {
                return false;
            }
            value = ScalarValue{machine_.fpr(static_cast<std::size_t>(index)), 64};
            return true;
        }
        if (group == "control") {
            static constexpr std::uint32_t kNumbers[] = {3, 6, 10, 8, 9};
            if (index < 0 || index >= 5) {
                return false;
            }
            std::uint32_t control = 0;
            if (!machine_.read_control_register(kNumbers[index], control)) {
                return false;
            }
            value = ScalarValue{control, 32};
            return true;
        }
        return false;
    }

    bool write_value(std::string_view group, int index,
                     ScalarValue value) override {
        if (group == "gpr") {
            if (index < 0 || index >= 16) {
                return false;
            }
            machine_.set_reg(static_cast<std::size_t>(index),
                             static_cast<std::uint32_t>(value.bits));
            return true;
        }
        if (group == "core") {
            // pc, sp, ticks, tsp, mctl, ptbr, far -- the CORE register order;
            // ticks is read-only and has no write case.
            switch (index) {
            case 0: machine_.set_pc(static_cast<std::uint32_t>(value.bits)); return true;
            case 1: machine_.set_sp(static_cast<std::uint32_t>(value.bits)); return true;
            case 3: machine_.set_tsp(static_cast<std::uint32_t>(value.bits)); return true;
            case 4: return machine_.write_control_register(10, static_cast<std::uint32_t>(value.bits));
            case 5: return machine_.write_control_register(8, static_cast<std::uint32_t>(value.bits));
            case 6: return machine_.write_control_register(9, static_cast<std::uint32_t>(value.bits));
            default: return false;
            }
        }
        if (group == "flags") {
            if (index < 0 || index >= 6) {
                return false;
            }
            const std::uint32_t mask = 1U << static_cast<unsigned>(index);
            const std::uint32_t flags = machine_.flags();
            machine_.set_flags(value.bits != 0 ? (flags | mask) : (flags & ~mask));
            return true;
        }
        if (group == "fpr") {
            if (index < 0 || index >= 16) {
                return false;
            }
            machine_.set_fpr(static_cast<std::size_t>(index), value.bits);
            return true;
        }
        if (group == "control") {
            static constexpr std::uint32_t kNumbers[] = {3, 6, 10, 8, 9};
            if (index < 0 || index >= 5) {
                return false;
            }
            return machine_.write_control_register(kNumbers[index],
                                                   static_cast<std::uint32_t>(value.bits));
        }
        return false;
    }

    bool read_flags(std::uint64_t& bits) const override {
        bits = machine_.flags();
        return true;
    }
    bool write_flags(std::uint64_t bits) override {
        machine_.set_flags(static_cast<std::uint32_t>(bits));
        return true;
    }

    bool read_matrix(std::string_view group, int row, int column,
                     float& value) const override {
        if (group != "tile" || row < 0 || row >= 4 || column < 0 || column >= 4) {
            return false;
        }
        value = machine_.tile_value(0, static_cast<std::size_t>(row * 4 + column));
        return true;
    }
    bool write_matrix(std::string_view group, int row, int column,
                      float value) override {
        if (group != "tile" || row < 0 || row >= 4 || column < 0 || column >= 4) {
            return false;
        }
        machine_.set_tile_value(0, static_cast<std::size_t>(row * 4 + column), value);
        return true;
    }

    bool read_memory(std::uint64_t address,
                     std::span<std::uint8_t> out) const override {
        for (std::size_t index = 0; index < out.size(); ++index) {
            std::uint8_t byte = 0;
            if (address + index > 0xFFFF'FFFFU ||
                !machine_.read8(static_cast<std::uint32_t>(address + index), byte)) {
                return false;
            }
            out[index] = byte;
        }
        return true;
    }

    bool write_memory(std::uint64_t address,
                      std::span<const std::uint8_t> in) override {
        for (std::size_t index = 0; index < in.size(); ++index) {
            if (address + index > 0xFFFF'FFFFU ||
                !machine_.write8(static_cast<std::uint32_t>(address + index),
                                 in[index])) {
                return false;
            }
        }
        return true;
    }

    static bool memory_opcode(std::uint8_t opcode) {
        switch (opcode) {
        case 0x01:  // LOAD
        case 0x02:  // STORE
        case 0x03:  // LOAD8U
        case 0x04:  // LOAD8S
        case 0x05:  // LOAD16U
        case 0x06:  // LOAD16S
        case 0x07:  // STORE8
        case 0x08:  // STORE16
        case 0x09:  // LEA
        case 0x10: case 0x11: case 0x12: case 0x13: case 0x14:
        case 0x15: case 0x16: case 0x17: case 0x18:  // indexed loads/stores
        case 0x46:  // LL
        case 0x47:  // SC
        case 0x50: case 0x51:  // FLOAD/FSTORE
        case 0x52: case 0x53:  // MLOAD/MSTORE
            return true;
        default:
            return false;
        }
    }

    static std::int64_t address_value(const kr32::isa::Instruction& instruction) {
        return instruction.extension
                   ? static_cast<std::int64_t>(
                         static_cast<std::int32_t>(instruction.extension_word))
                   : static_cast<std::int64_t>(instruction.immediate);
    }

    bool disassemble(std::uint64_t address, InstructionView& out) const override {
        if (address > 0xFFFF'FFFFU) {
            return false;
        }
        out = InstructionView{};
        std::array<std::uint8_t, 8> bytes{};
        if (!read_memory(address, bytes)) {
            return false;
        }
        kr32::disassembler::Options options;
        options.base = static_cast<std::uint32_t>(address);
        options.start = static_cast<std::uint32_t>(address);
        options.max_words = 2;
        const std::string text = kr32::disassembler::disassemble(
            std::vector<std::uint8_t>(bytes.begin(), bytes.end()), options);
        const std::size_t line_end = text.find('\n');
        const std::string first_line =
            line_end == std::string::npos ? text : text.substr(0, line_end);
        std::string operands;
        std::size_t words = 0;
        const std::string mnemonic =
            disassembly_mnemonic(first_line, operands, words);
        if (mnemonic.empty()) {
            return false;
        }
        out.address = address;
        out.length = static_cast<unsigned>(words == 0 ? 4 : words * 4);
        out.bytes.fill(0);
        for (std::size_t index = 0; index < bytes.size(); ++index) {
            out.bytes[index] = bytes[index];
        }
        out.mnemonic = mnemonic;
        out.operands = operands;
        out.help = mnemonic + (operands.empty() ? "" : " " + operands);

        // Structured operands for the shared label resolver. The kr32 word
        // encoder keeps the frame base in R7 and the addressing mode in `field`;
        // only a base-R7 memory form is a frame slot. Branch/call literals and
        // absolute memory addresses are resolved against the debug symbol table.
        std::uint32_t words_arr[2] = {0, 0};
        for (std::size_t index = 0; index < 8; ++index) {
            words_arr[index / 4] |= static_cast<std::uint32_t>(bytes[index])
                                    << (8 * (index % 4));
        }
        kr32::isa::Instruction decoded;
        if (kr32::isa::decode(words_arr, 2, decoded)) {
            if (decoded.literal &&
                (mnemonic == "CALL" || mnemonic == "JMP" || mnemonic == "JZ" ||
                 mnemonic == "JNZ" || mnemonic == "JCS" || mnemonic == "JNC" ||
                 mnemonic == "JMI" || mnemonic == "JPL" || mnemonic == "JVS" ||
                 mnemonic == "JVC" || mnemonic == "JHI" || mnemonic == "JLS" ||
                 mnemonic == "JGE" || mnemonic == "JLT" || mnemonic == "JGT" ||
                 mnemonic == "JLE")) {
                out.has_target = true;
                out.target = static_cast<std::uint64_t>(
                    static_cast<std::uint32_t>(address_value(decoded)));
            }
            if (memory_opcode(decoded.opcode)) {
                if (decoded.field == 5) {
                    out.has_constant = true;
                    out.constant = static_cast<std::uint64_t>(
                        static_cast<std::uint32_t>(address_value(decoded)));
                }
                if (decoded.rs1 == 7 && (decoded.field == 2 || decoded.field == 3)) {
                    out.has_frame_offset = true;
                    out.frame_offset =
                        decoded.field == 2 ? 0 : address_value(decoded);
                }
            }
            if (member_is_candidate(decoded)) {
                out.member = member_comment_for(
                    info_, address,
                    [this](std::uint64_t at,
                           kr32::isa::Instruction& instruction,
                           std::uint32_t& length) {
                        return decode_instruction(at, instruction, length);
                    });
            }
        }
        return true;
    }

    std::vector<RawFrame> unwind() const override {
        return unwind_with(info_, machine_);
    }

    // Memory-usage phase 2: the loaded images' sections, the stack window the
    // machine fixes, and the framebuffer, device and (under KR32OS) heap windows.
    // The machine tracks no heap or stack high-water mark, so neither is reported
    // (the peak stays unknown).
    std::vector<MemorySpan> memory_usage() const override {
        std::vector<MemorySpan> spans;
        for (const LoadedImageSections& image : images_) {
            append_image_spans(spans, image);
        }

        const StackWindow window = stack_window();
        MemorySpan stack;
        stack.role = MemoryRole::Stack;
        stack.name = "stack";
        stack.base = window.base;
        stack.reserved = window.top - window.base;
        if (window.sp_known) {
            stack.used = window.top - window.sp;
            stack.used_known = true;
        }
        spans.push_back(std::move(stack));

        if (os_mode_) {
            // The kernel's bump heap window is a machine constant, but how much
            // of it is in use is guest state the debugger cannot read reliably,
            // so the used count stays unknown.
            MemorySpan heap;
            heap.role = MemoryRole::Heap;
            heap.name = "heap";
            heap.base = kOsHeapStart;
            heap.reserved = kOsHeapEnd - kOsHeapStart;
            spans.push_back(std::move(heap));
        }

        // The framebuffer aperture and the MMIO device window are machine memory
        // the program addresses but does not own: no program used count applies.
        MemorySpan framebuffer;
        framebuffer.role = MemoryRole::Other;
        framebuffer.name = "framebuffer";
        framebuffer.base = kr32::core::kFramebufferBase;
        framebuffer.reserved = kr32::core::kFramebufferSize;
        spans.push_back(std::move(framebuffer));

        MemorySpan mmio;
        mmio.role = MemoryRole::Other;
        mmio.name = "mmio";
        mmio.base = kr32::core::kDeviceBase;
        mmio.reserved = kr32::core::kDeviceWindow;
        spans.push_back(std::move(mmio));
        return spans;
    }

    StackUsage stack_usage() const override {
        const StackWindow window = stack_window();
        if (!window.sp_known) {
            return {};
        }
        StackUsage usage;
        usage.base = window.base;
        usage.top = window.top;
        usage.current = usage.top - window.sp;
        return usage;
    }

    IComPort* com_port() override { return this; }
    const IVideoSource* video() const override {
        return os_mode_ ? this : nullptr;
    }
    // The common display device (SYS 60) is host state in both modes: a loaded
    // standalone guest, a guest OS's kernel and its user programs all reach the
    // same TextDisplay through the syscall handler below.
    ITextDisplay* text_display() override {
        if (display_view_ == nullptr) {
            display_view_ = std::make_unique<GuestTextDisplay>(display_);
        }
        return display_view_.get();
    }

    // IComPort.
    std::string name() const override { return "COM1"; }

    ComPortStatus status() const override {
        ComPortStatus result;
        if (os_mode_) {
            result.rx_ready = devices_.serial().available() > 0;
            result.overrun = overrun_ || devices_.serial().overrun();
        } else {
            result.rx_ready = !com_input_.empty();
            result.overrun = overrun_;
        }
        result.tx_ready = true;
        return result;
    }

    bool read_output(std::uint8_t& byte) override {
        if (os_mode_) {
            if (os_output_.empty()) {
                os_output_ = devices_.serial().take_output();
            }
            if (os_output_.empty()) {
                return false;
            }
            byte = static_cast<std::uint8_t>(os_output_.front());
            os_output_.erase(os_output_.begin());
            return true;
        }
        if (com_output_.empty()) {
            return false;
        }
        byte = com_output_.front();
        com_output_.pop_front();
        return true;
    }

    bool write_input(std::uint8_t byte) override {
        if (os_mode_) {
            return devices_.serial().push_input(byte);
        }
        if (com_input_.size() >= 4096) {
            overrun_ = true;
            return false;
        }
        com_input_.push_back(byte);
        return true;
    }

    void clear_overrun() override {
        overrun_ = false;
    }

    // IVideoSource.
    bool frame(FramebufferView& out) const override {
        if (!os_mode_) {
            return false;
        }
        const kr32::core::FramebufferDevice::CommittedFrame& frame =
            devices_.framebuffer().frame();
        if (!frame.enabled) {
            return false;
        }
        const std::span<const std::uint8_t> pixels =
            devices_.framebuffer().frame_pixels();
        if (pixels.empty()) {
            return false;
        }
        out.width = static_cast<int>(frame.width);
        out.height = static_cast<int>(frame.height);
        out.stride = static_cast<int>(frame.stride);
        out.frame_number = frame.number;
        out.pixels = pixels;
        return true;
    }

    std::uint64_t framebuffer_base() const override {
        return kr32::core::kFramebufferBase;
    }

    bool load_standalone(const std::string& path, const Options& options,
                         std::string& error) {
        image_path_ = path;
        image_bytes_ = read_file(path, error);
        if (image_bytes_.empty()) {
            return false;
        }
        if (!load_standalone_machine(image_bytes_, error)) {
            return false;
        }
        DebugInfo info;
        if (!kdbg::read_section(image_bytes_, info, error)) {
            return false;
        }
        resolve_sources(info, path, options.source_roots);
        info_ = std::move(info);
        return true;
    }

    bool load_os(const std::string& kernel_path, const std::string& bios_path,
                 const Options& options, std::string& error) {
        os_mode_ = true;
        os_kernel_path_ = kernel_path;
        os_bios_path_ = bios_path;
        kernel_bytes_ = read_file(kernel_path, error);
        if (kernel_bytes_.empty()) {
            return false;
        }
        bios_bytes_ = read_file(bios_path, error);
        if (bios_bytes_.empty()) {
            return false;
        }
        if (!load_os_machine(kernel_bytes_, bios_bytes_, error)) {
            return false;
        }
        DebugInfo merged;
        bool has_info = false;
        std::string info_error;
        DebugInfo kernel_info;
        if (kdbg::read_section(kernel_bytes_, kernel_info, info_error)) {
            merged = std::move(kernel_info);
            has_info = true;
        }
        info_error.clear();
        DebugInfo bios_info;
        if (kdbg::read_section(bios_bytes_, bios_info, info_error)) {
            if (has_info) {
                merge_debug_info(merged, bios_info);
            } else {
                merged = std::move(bios_info);
                has_info = true;
            }
        }
        if (has_info) {
            resolve_sources(merged, kernel_path, options.source_roots);
            info_ = std::move(merged);
        } else {
            info_ = {};
        }
        return true;
    }

    const DebugInfo& info() const { return info_; }

private:
    // Decodes one instruction for the member-access analysis without rendering
    // its text. The length is the same 4/8-byte split `disassemble` publishes.
    bool decode_instruction(std::uint64_t address,
                            kr32::isa::Instruction& decoded,
                            std::uint32_t& length) const {
        if (address > 0xFFFF'FFFFU) {
            return false;
        }
        std::array<std::uint8_t, 8> bytes{};
        if (!read_memory(address, bytes)) {
            return false;
        }
        std::uint32_t words[2] = {0, 0};
        for (std::size_t index = 0; index < bytes.size(); ++index) {
            words[index / 4] |= static_cast<std::uint32_t>(bytes[index])
                                << (8 * (index % 4));
        }
        if (!kr32::isa::decode(words, 2, decoded)) {
            return false;
        }
        length = decoded.extension ? 8U : 4U;
        return true;
    }

    // The stack window the selected context's SP belongs to. A standalone image
    // uses the machine's stack above the guard page; KR32OS keeps its kernel
    // stack below 1 MiB and a user process's stack near the top of the low
    // 4 MiB virtual window.
    struct StackWindow {
        std::uint64_t base = 0;
        std::uint64_t top = 0;
        std::uint64_t sp = 0;
        bool sp_known = false;
    };

    StackWindow stack_window() const {
        StackWindow window;
        window.base = kr32::core::kRamBase;
        window.top = machine_.stack_top();
        if (os_mode_) {
            window.base = os_stack_base();
            window.top = kOsStackTop;
        }
        std::uint64_t sp = 0;
        if (!read_stack_pointer(sp)) {
            return window;
        }
        if (os_mode_ && sp >= kOsUserStackFirst && sp <= kOsUserStackTop) {
            window.base = kOsUserStackFirst;
            window.top = kOsUserStackTop;
        }
        if (sp < window.base || sp > window.top) {
            return window;
        }
        window.sp = sp;
        window.sp_known = true;
        return window;
    }

    // The kernel stack grows down toward the loaded kernel image, so its floor is
    // the first page above the highest allocated RAM section; its top is the
    // BIOS/kernel stack top of the KR32OS memory map.
    std::uint64_t os_stack_base() const {
        const std::uint64_t ram_end =
            static_cast<std::uint64_t>(kr32::core::kRamBase) + machine_.ram_size();
        std::uint64_t end = kr32::core::kRamBase;
        for (const LoadedImageSections& image : images_) {
            for (const LoadedSection& section : image.sections) {
                const std::uint64_t section_end =
                    static_cast<std::uint64_t>(section.base) + section.size;
                if (section_end <= ram_end) {
                    end = std::max(end, section_end);
                }
            }
        }
        return (end + 0xFFF) & ~std::uint64_t{0xFFF};
    }

    static StopResult convert(const kr32::core::StepResult& result) {
        switch (result.kind) {
        case kr32::core::StepResult::Kind::Retired:
            return StopResult{StopKind::Retired, {}};
        case kr32::core::StepResult::Kind::Halted:
            return StopResult{StopKind::Halted, "halted"};
        case kr32::core::StepResult::Kind::Raised:
            return StopResult{StopKind::Fault, "KR32 fault"};
        case kr32::core::StepResult::Kind::FaultDelivered:
            // Hardware interrupt delivery is control transfer the kernel handles,
            // not a fault in the program being debugged. Vectors 16..31 are the
            // hardware range; treating them as stops made a periodic timer look
            // like a halted boot. A software INT (32..255) still stops.
            if (result.fault.kind == kr32::core::FaultKind::SoftwareInterrupt &&
                result.fault.vector >= 16 && result.fault.vector <= 31) {
                return StopResult{StopKind::Retired, {}};
            }
            return StopResult{StopKind::Fault, "KR32 fault delivered"};
        }
        return StopResult{StopKind::Fault, "unknown KR32 result"};
    }

    void build_layout() {
        layout_ = {};
        layout_.name = "KR32";
        layout_.address_bits = 32;
        layout_.pointer_bits = 32;
        layout_.instruction_alignment = 4;
        // KR32 instructions are 4 bytes, or 8 when an extension word carries a
        // 32-bit immediate/target. The disassembler reports the decoded length.
        layout_.variable_instruction_length = true;
        layout_.little_endian = true;
        layout_.step_unit = "instructions";
        layout_.has_com_port = true;
        layout_.has_framebuffer = os_mode_;
        layout_.has_text_display = true;

        RegisterGroup gpr;
        gpr.id = "gpr";
        gpr.title = "REGISTERS";
        gpr.kind = GroupKind::Registers;
        gpr.columns = 2;
        for (int index = 0; index < 16; ++index) {
            RegisterDef definition;
            definition.id = "r" + std::to_string(index);
            definition.label = "R" + std::to_string(index);
            definition.bits = 32;
            definition.format = ValueFormat::Hex;
            if (index == 7) {
                // R7 is the frame pointer. Show it as FP like kr216/kr232; the
                // id stays "r7" so the architectural register name and its
                // GPR index remain addressable (debugger expressions, DAP).
                definition.role = RegisterRole::Fp;
                definition.label = "FP";
            }
            gpr.registers.push_back(std::move(definition));
        }
        layout_.groups.push_back(std::move(gpr));

        // CORE holds PC, SP and the machine state. The frame pointer is not
        // repeated here: it is R7 in REGISTERS, already marked with the Fp
        // role, and a second FP row would expose one register twice.
        RegisterGroup core;
        core.id = "core";
        core.title = "CORE";
        core.kind = GroupKind::Values;
        core.columns = 2;
        core.registers = {
            RegisterDef{"pc", "PC", 32, ValueFormat::Hex, RegisterRole::Pc, true},
            RegisterDef{"sp", "SP", 32, ValueFormat::Hex, RegisterRole::Sp, true},
            RegisterDef{"ticks", "TICKS", 64, ValueFormat::Unsigned,
                        RegisterRole::Other, false},
            RegisterDef{"tsp", "TSP", 32, ValueFormat::Hex, RegisterRole::Other, true},
            RegisterDef{"mctl", "MCTL", 32, ValueFormat::Hex, RegisterRole::Other, true},
            RegisterDef{"ptbr", "PTBR", 32, ValueFormat::Hex, RegisterRole::Other, true},
            RegisterDef{"far", "FAR", 32, ValueFormat::Hex, RegisterRole::Other, false},
        };
        layout_.groups.push_back(std::move(core));

        RegisterGroup flags;
        flags.id = "flags";
        flags.title = "FLAGS";
        flags.kind = GroupKind::Flags;
        flags.columns = 6;
        flags.registers = {
            RegisterDef{"z", "Z", 1, ValueFormat::Bool, RegisterRole::Flags, true},
            RegisterDef{"n", "N", 1, ValueFormat::Bool, RegisterRole::Flags, true},
            RegisterDef{"c", "C", 1, ValueFormat::Bool, RegisterRole::Flags, true},
            RegisterDef{"v", "V", 1, ValueFormat::Bool, RegisterRole::Flags, true},
            RegisterDef{"i", "I", 1, ValueFormat::Bool, RegisterRole::Flags, true},
            RegisterDef{"k", "K", 1, ValueFormat::Bool, RegisterRole::Flags, true},
        };
        layout_.groups.push_back(std::move(flags));
        layout_.flags = {
            FlagDef{"z", "Z", "Zero", 0, true},
            FlagDef{"n", "N", "Negative", 1, true},
            FlagDef{"c", "C", "Carry", 2, true},
            FlagDef{"v", "V", "Overflow", 3, true},
            FlagDef{"i", "I", "Interrupt enable", 4, true},
            FlagDef{"k", "K", "Kernel mode", 5, true},
        };

        RegisterGroup fpr;
        fpr.id = "fpr";
        fpr.title = "FPR";
        fpr.kind = GroupKind::Values;
        fpr.columns = 2;
        for (int index = 0; index < 16; ++index) {
            fpr.registers.push_back(RegisterDef{
                "f" + std::to_string(index), "F" + std::to_string(index), 64,
                ValueFormat::Float64, RegisterRole::Other, true});
        }
        layout_.groups.push_back(std::move(fpr));

        RegisterGroup control;
        control.id = "control";
        control.title = "CONTROL";
        control.kind = GroupKind::Values;
        control.columns = 2;
        control.registers = {
            RegisterDef{"cr3", "CR3", 32, ValueFormat::Hex, RegisterRole::Other, true},
            RegisterDef{"cr6", "CR6", 32, ValueFormat::Hex, RegisterRole::Other, true},
            RegisterDef{"cr10", "CR10", 32, ValueFormat::Hex, RegisterRole::Other, true},
            RegisterDef{"ptbr", "PTBR", 32, ValueFormat::Hex, RegisterRole::Other, true},
            RegisterDef{"far", "FAR", 32, ValueFormat::Hex, RegisterRole::Other, false},
        };
        layout_.groups.push_back(std::move(control));

        RegisterGroup tile;
        tile.id = "tile";
        tile.title = "TILE 0";
        tile.kind = GroupKind::Matrix;
        // The tile unit operates on one 4x4 f32 transform matrix (16 floats).
        tile.matrix_rows = 4;
        tile.matrix_columns = 4;
        layout_.groups.push_back(std::move(tile));

        layout_.memory = {
            MemoryRegion{"ram", kr32::core::kRamBase, machine_.ram_size(), true,
                         true, true},
            MemoryRegion{"rom", kr32::core::kRomBase, kr32::core::kRomSize, true,
                         false, true},
            MemoryRegion{"framebuffer", kr32::core::kFramebufferBase,
                         kr32::core::kFramebufferSize, true, true, false},
            MemoryRegion{"mmio", kr32::core::kDeviceBase, kr32::core::kDeviceWindow,
                         true, true, false},
        };
    }

    bool load_standalone_machine(const std::vector<std::uint8_t>& bytes,
                                 std::string& error) {
        kr32::container::Error container_error;
        kr32::container::Image image;
        if (!kr32::container::read(bytes, image, container_error)) {
            error = container_error.message;
            return false;
        }
        kr32::container::LoadedImage loaded;
        if (!kr32::container::load_into(machine_, image, loaded, error)) {
            return false;
        }
        images_.clear();
        images_.push_back(collect_sections(image, ""));
        machine_.reset(image.entry);
        sleep_gate_.reset();
        // A load is a fresh device state: the display starts blank with its
        // default geometry, colours and input queues, as it does under `kr32 vm`.
        display_.reset();
        if (!machine_.setup_arguments({}, "program", error)) {
            return false;
        }
        install_syscalls();
        os_mode_ = false;
        build_layout();
        return true;
    }

    bool load_os_machine(const std::vector<std::uint8_t>& kernel,
                         const std::vector<std::uint8_t>& bios,
                         std::string& error) {
        kr32::container::Error container_error;
        kr32::container::Image kernel_image;
        kr32::container::Image bios_image;
        if (!kr32::container::read(kernel, kernel_image, container_error)) {
            error = "kernel: " + container_error.message;
            return false;
        }
        if (!kr32::container::read(bios, bios_image, container_error)) {
            error = "bios: " + container_error.message;
            return false;
        }
        kr32::container::LoadedImage loaded;
        if (!kr32::container::load_into(machine_, kernel_image, loaded, error)) {
            return false;
        }
        if (!kr32::container::load_into(machine_, bios_image, loaded, error)) {
            return false;
        }
        images_.clear();
        images_.push_back(collect_sections(kernel_image, "kernel"));
        images_.push_back(collect_sections(bios_image, "bios"));
        machine_.reset();
        sleep_gate_.reset();
        // KR32OS boots with a fresh common display; the kernel and its user
        // programs then own it through SYS 60.
        display_.reset();
        if (!machine_.setup_arguments({}, "program", error)) {
            return false;
        }
        kr32::os::BootInfo boot{};
        boot.magic = kr32::os::kBootInfoMagic;
        boot.version = kr32::os::kBootInfoVersion;
        boot.size = sizeof(kr32::os::BootInfo);
        boot.ram_base = kr32::core::kRamBase;
        boot.ram_size = machine_.ram_size();
        boot.kernel_base = 0x0002'0000;
        boot.kernel_size = 0;
        for (const kr32::container::Section& section : kernel_image.sections) {
            if ((section.flags & kr32::container::Alloc) != 0 &&
                section.address >= 0x0002'0000) {
                boot.kernel_size =
                    std::max(boot.kernel_size, section.address + section.size -
                                                   0x0002'0000U);
            }
        }
        boot.kernel_entry = 0x0002'0000;
        boot.framebuffer_base = kr32::core::kFramebufferBase;
        boot.framebuffer_size = kr32::core::kFramebufferSize;
        boot.framebuffer_stride = kr32::core::kFramebufferStride;
        boot.framebuffer_format = 1;
        if (!kr32::os::write_boot_info(machine_, boot, error)) {
            return false;
        }
        devices_.reset();
        devices_.attach_machine(machine_);
        machine_.attach_devices(&devices_);
        install_syscalls();
        os_mode_ = true;
        build_layout();
        return true;
    }

    bool load_os_bytes(std::vector<std::uint8_t> kernel,
                       std::vector<std::uint8_t> bios, const Options& options,
                       std::string& error) {
        os_mode_ = true;
        kernel_bytes_ = std::move(kernel);
        bios_bytes_ = std::move(bios);
        if (!load_os_machine(kernel_bytes_, bios_bytes_, error)) {
            return false;
        }
        DebugInfo merged;
        bool has_info = false;
        std::string info_error;
        DebugInfo kernel_info;
        if (kdbg::read_section(kernel_bytes_, kernel_info, info_error)) {
            merged = std::move(kernel_info);
            has_info = true;
        }
        info_error.clear();
        DebugInfo bios_info;
        if (kdbg::read_section(bios_bytes_, bios_info, info_error)) {
            if (has_info) {
                merge_debug_info(merged, bios_info);
            } else {
                merged = std::move(bios_info);
                has_info = true;
            }
        }
        if (has_info) {
            resolve_sources(merged, os_kernel_path_, options.source_roots);
            info_ = std::move(merged);
        } else {
            info_ = {};
        }
        return true;
    }

    void install_syscalls() {
        machine_.set_syscall_handler(
            [this](kr32::core::Machine& current, std::uint32_t vector) {
                if (vector == 33) {
                    // Family stdio is the DISPLAY terminal page: kr216 and kr232
                    // runtime putchar writes their text display. The debug serial
                    // COM page is separate and does not carry printf output.
                    display_.put(static_cast<std::uint16_t>(current.reg(0) & 0xFFU));
                    return true;
                }
                if (vector == 34) {
                    if (com_input_.empty()) {
                        current.set_reg(0, 0xFFFF'FFFFU);
                    } else {
                        current.set_reg(0, com_input_.front());
                        com_input_.pop_front();
                    }
                    return true;
                }
                if (vector == 32) {
                    current.halt(current.reg(0));
                    return true;
                }
                // The family millisecond sleep (SYS 64, ADR 0081): the adapter
                // installs its own handler, so a loaded or debugged guest's
                // sleep must block the host here exactly as it does under
                // `kr32 vm`; falling through would trap on the vector table.
                if (vector == kr32::vm::syscall::Sleep) {
                    // Yield the debugger for this sleep instead of blocking the
                    // UI thread; `kr32 vm`'s host still sleeps synchronously.
                    sleep_gate_.request(current.reg(0));
                    current.set_reg(0, 0);
                    return true;
                }
                // The common display device (SYS 60): the adapter serves the
                // family's canonical block through the same shared dispatch as
                // `kr32 vm`, so a loaded guest can call display_* and poll input
                // while a debugger session is attached. A kr32OS user program
                // reaches it from kernel mode through the kernel's display
                // syscall, and the current translation then validates the
                // kernel's buffer instead of a user address.
                if (vector == 60) {
                    (void)kr32::vm::dispatch_display(current, display_);
                    return true;
                }
                // The family memory hypercall (SYS 61): the shared bridge
                // validates the request block and both ranges through the
                // current translation and does the move with the host
                // implementation, so a debug session sees the same behaviour
                // as `kr32 vm`.
                if (vector == 61) {
                    current.set_reg(
                        0, static_cast<std::uint32_t>(kr32::vm::dispatch_memory(current)));
                    return true;
                }
                // Bulk guest memory (77/78): the raw services. The C library
                // uses SYS 61; these stay for callers that want the direct form.
                if (vector == 77 || vector == 78) {
                    constexpr std::uint32_t kFault = 0xFFFF'FFF2U;  // -EFAULT
                    constexpr std::uint32_t kValue = 0xFFFF'FFEAU;  // -EINVAL
                    const std::uint32_t destination = current.reg(0);
                    const std::uint32_t count = current.reg(2);
                    const bool overflows =
                        static_cast<std::uint64_t>(destination) + count >
                        static_cast<std::uint64_t>(0xFFFF'FFFFU) + 1U;
                    if (overflows) {
                        current.set_reg(0, kValue);
                        return true;
                    }
                    if (vector == 77) {
                        const std::uint32_t source = current.reg(1);
                        if (static_cast<std::uint64_t>(source) + count >
                            static_cast<std::uint64_t>(0xFFFF'FFFFU) + 1U) {
                            current.set_reg(0, kValue);
                            return true;
                        }
                        current.set_reg(0, current.copy_memory(destination, source, count)
                                               ? count
                                               : kFault);
                        return true;
                    }
                    const std::uint32_t element_size = current.reg(3);
                    if (element_size != 1U && element_size != 2U &&
                        element_size != 4U) {
                        current.set_reg(0, kValue);
                        return true;
                    }
                    current.set_reg(0, current.fill_memory(destination, current.reg(1),
                                                           element_size, count)
                                           ? count
                                           : kFault);
                    return true;
                }
                return false;
            });
    }

    kr32::core::Machine machine_;
    krdbg::SleepGate sleep_gate_;
    kr32::core::DeviceBus devices_;
    TargetLayout layout_;
    // The allocated sections of every loaded image, for the memory summary.
    std::vector<LoadedImageSections> images_;
    DebugInfo info_;
    bool os_mode_ = false;
    bool overrun_ = false;
    std::string image_path_;
    std::string os_kernel_path_;
    std::string os_bios_path_;
    std::vector<std::uint8_t> image_bytes_;
    std::vector<std::uint8_t> kernel_bytes_;
    std::vector<std::uint8_t> bios_bytes_;
    std::deque<std::uint8_t> com_output_;
    std::deque<std::uint8_t> com_input_;
    std::string os_output_;
    // The common display device (SYS 60) and the debugger view over it. The
    // device is host state in both modes, like `kr32 vm`'s Host::display().
    krcm::display::TextDisplay display_;
    std::unique_ptr<GuestTextDisplay> display_view_;
};

} // namespace

bool load_standalone(const std::string& image_path, const Options& options,
                     LoadedProgram& program, std::string& error) {
    auto target = std::make_unique<Kr32Target>();
    if (!target->load_standalone(image_path, options, error)) {
        return false;
    }
    program.info = target->info();
    program.image_path = image_path;
    program.target = std::move(target);
    return true;
}

} // namespace krdbg::kr32adapter
