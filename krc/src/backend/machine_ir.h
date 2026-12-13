// The machine-level representation R1 needs (docs/optimize.md §7, row R1).
//
// The backends emit text instruction by instruction, so the frame layout, the
// argument layout and the register choice are decided by separate mechanisms that
// each consult the emitter's internal state. That is why the two attempts at
// frame-slot reuse in `implementation.md` (`2026-11-19T01:30:20`, `01:43:57`) both
// miscompiled: a pass can see the IR's operands, but not the places `emit_copy`,
// `emit_phi_copies` and the argument paths touch a slot.
//
// This header is the first step of the fix and nothing depends on it yet: a
// function is lowered to a list of machine instructions with operands named
// explicitly, and printed back. When the lowering reproduces the current text
// byte for byte, the representation can start carrying decisions — a virtual
// register per value, a slot plan with one owner — instead of describing them after
// the fact.
//
// Nothing here is target-neutral by accident: the opcodes are KR32's, because that
// is the target R1 is measured on first.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace krc::backend::machine {

// The KR32 instructions the backend emits today, taken from the mnemonic histogram
// of `kr32/libc.c` at `-O1` rather than from the ISA manual: a representation that
// cannot express what is currently emitted is not a step toward replacing it. A
// mnemonic that appears later is added with its lowering.
enum class Opcode {
    Mov,
    Load,
    Load8S,
    Load8U,   // LOAD8U: unsigned byte load
    Store,        // STORE [addr], Rs
    Store8,       // STORE8 [addr], Rs
    LoadFloat,    // FLOAD.D Rd, [addr]
    StoreFloat,   // FSTORE.D [addr], Fd
    Lea,
    Add,
    Sub,
    Mul,
    MulHighUnsigned,  // MULHU: the high word of an unsigned product
    DivideSigned,     // DIVS
    ModuloSigned,     // MODS
    And,
    Or,
    Xor,
    Shl,
    Shr,          // logical
    Sar,
    Cmp,
    // Floating point: `.D` double, `.S` single, `FCVT` converts between them and to
    // and from integer, `FLT.D`/`FLE.D` compare. Taken from the mnemonics the corpus
    // emits; a representation that cannot express them cannot replace the emitter.
    FLoadWord,           // FLOAD.W Rd, [addr]
    FStoreWord,          // FSTORE.W [addr], Fd
    FAddDouble,
    FAddSingle,
    FSubDouble,
    FSubSingle,
    FMulDouble,
    FMulSingle,
    FDivDouble,
    FDivSingle,
    FCompareEqual,       // FEQ.D
    FCompareEqualSingle, // FEQ.S
    FCompareLess,        // FLT.D
    FCompareLessSingle,  // FLT.S
    FCompareLessOrEqual, // FLE.D
    FCompareLessOrEqualSingle, // FLE.S
    ConvertDoubleToSingle, // FCVT.S.D
    ConvertSingleToDouble, // FCVT.D.S
    ConvertWordToDouble,   // FCVT.D.W
    ConvertDoubleToWord,   // FCVT.W.D
    ConvertFloatToWordSingle, // FCVT.W.S (single to word)
    ConvertWordToFloatSingle, // FCVT.S.W (word to single)
    Jump,         // JMP
    JumpIfZero,   // JZ
    JumpIfNotZero, // JNZ
    JumpIfCarry,   // JCC: a conditional branch on a flag the previous compare set
    // The unsigned condition family the comparison predicates name: carry set is
    // unsigned greater-or-equal, higher is unsigned greater, lower-or-same is
    // unsigned less-or-equal. JCC (carry clear) is unsigned less-than, so these are
    // the three inverses a branch selection needs and could not name before
    // (docs/targets/kr32.md: the `JCOND` aliases).
    JumpIfCarrySet,     // JCS
    JumpIfHigher,       // JHI
    JumpIfLowerOrSame,  // JLS
    JumpIfLess,   // JLT
    JumpIfGreater,
    JumpIfLessOrEqual,
    JumpIfGreaterOrEqual,
    Call,
    Return,       // RET
    Push,
    Pop,
    AdjustStack,  // ADJSP
    Halt,
    Nop,
};

// What an operand names. `Register` is a physical register once selection is done
// and stays physical through allocation; `Virtual()` is what allocation assigns.
// `FrameOffset` is an address off the frame pointer, `Symbol` an external name.
struct Operand {
    enum class Kind {
        PhysicalRegister,
        FloatRegister,
        VirtualRegister,
        Immediate,
        FrameOffset,
        Symbol
    };

    Kind kind = Kind::Immediate;
    std::int64_t value = 0;   // register number, immediate value, or address offset
    std::string symbol;       // a Symbol's name, or an address's base register
    // An address may be written with or without a displacement: the backend emits
    // `[R7 + 0]` for a zero offset and `[SP]` for the frame base. Both are text, and
    // the difference has to survive the round trip.
    bool displacement = true;

    [[nodiscard]] static Operand physical(int number);
    [[nodiscard]] static Operand float_register(int number);
    [[nodiscard]] static Operand virtual_register(int number);
    [[nodiscard]] static Operand immediate(std::int64_t value);
    [[nodiscard]] static Operand frame_offset(std::int64_t offset);
    // A register-relative address: `[R7 + 12]`, and `[SP]` with an offset of zero for
    // the frame base itself, which cannot be expressed as a frame offset.
    [[nodiscard]] static Operand address(std::string base, std::int64_t offset);
    // `[<base>]` with no displacement. Distinct from `address(base, 0)`, which prints
    // `[<base> + 0]`: the emitter writes both forms and they are different text.
    [[nodiscard]] static Operand bare_address(std::string base);
    [[nodiscard]] static Operand named(std::string symbol);
};

// One machine instruction. `operands` is in the assembler's textual order, which is
// what the printer and the allocator both need; `comment` carries the trailing
// `; ...` text so that a lowered function can be compared with the current emitter's
// output character for character. A store-family instruction (`Store`, `Store8`,
// `StoreFloat`, `FStoreWord`) carries the address first and the source register
// second, matching `STORE [addr], Rs`; every other instruction keeps its own
// natural order (a load names its destination first).
struct Instruction {
    Opcode opcode = Opcode::Nop;
    std::vector<Operand> operands;
    std::string comment;

    // Data flow, recorded beside the printed operands rather than instead of them
    // (ADR 0051). `virtual_destination` is the value this instruction defines, and
    // `virtual_sources` the values it reads, both as virtual register numbers; `-1`
    // means "not a value" — a frame address, a call symbol, an ABI register. Printing
    // ignores both, so the recorded text stays the emitted text and the equality tests
    // keep working while allocation is built on the annotations.
    int virtual_destination = -1;
    std::vector<int> virtual_sources;
};

struct Block {
    std::string label;   // the `.L...` label this block starts at, if any
    std::vector<Instruction> instructions;
};

struct Function {
    std::string symbol;
    std::vector<Block> blocks;
};

// Prints one instruction in the assembler's syntax. The printer is the part that
// makes the representation verifiable: lowering is only trustworthy when this
// reproduces the backend's current text exactly.
[[nodiscard]] std::string mnemonic(Opcode opcode);
[[nodiscard]] std::string print_instruction(const Instruction& instruction);
[[nodiscard]] std::string print_function(const Function& function);

// Parses one emitted instruction line back into the representation, or returns
// nullopt when the line is not an instruction (a label, a directive, a comment, or
// blank). This exists so the printer can be *checked* rather than asserted: a
// round-trip test over real emitted assembly fails on any line shape the
// representation cannot express, which is the only way to know that a lowering
// written against it is not silently lossy.
[[nodiscard]] std::optional<Instruction> parse_instruction(std::string_view line);

// The opcode a mnemonic names, for the emit sites that carry the mnemonic as a
// string today. Returns nullopt for a mnemonic the representation does not know,
// which lets a caller fall back rather than guess.
[[nodiscard]] std::optional<Opcode> mnemonic_to_opcode(std::string_view name);

// One operand in the assembler's syntax. Public so a caller that must emit a
// mnemonic the representation does not know can still produce the right text rather
// than substituting a different instruction.
[[nodiscard]] std::string print_operand(const Operand& operand);


}  // namespace krc::backend::machine
