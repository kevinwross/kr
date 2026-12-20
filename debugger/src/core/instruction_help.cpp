#include "krdbg/instruction_help.h"

#include <cctype>
#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace krdbg {
namespace {

// Every mnemonic a debugger row can show, with its descriptive Name, canonical
// placeholder Signature and one-sentence Description.
//
// Entries with target == Any are shared by the kr216 and kr232 decoders, whose
// mnemonics and operand shapes agree. Entries with target == Kr32 carry the
// uppercase/suffixed spelling that disassembler prints and, where the two
// families differ, the kr32 operand shape (three-operand ALU, two-operand
// NOT/NEG, JUMP/JUMP-if-condition names, flat FP mnemonics).
//
// The lists that prove coverage live in tests/test_instruction_help.cpp, one
// per VM, derived from the decoder/disassembler sources and the ISA references:
//   kr232: vm/kr232/src/decoder.cpp (Short, Compact, Normal, F0/F1/F3-FB)
//   kr216: vm/kr216/src/disasm.cpp + include/kr216/encoding.h (all Op rows)
//   kr32:  vm/kr32/src/dis/disassembler.cpp (all opcode and escape cases)
// plus the documented assembler aliases and the invalid-encoding fallbacks
// (.byte / .word) the adapters render.
struct Entry {
    std::string_view mnemonic;  // normalized lowercase lookup spelling
    InstructionTarget target;
    std::string_view name;
    std::string_view signature;
    std::string_view description;
};

constexpr Entry kEntries[] = {
    // ---------------------------------------------------------------------
    // Shared kr216 / kr232 mnemonics
    // ---------------------------------------------------------------------

    // Short class, register class and system encodings.
    {"nop", InstructionTarget::Any, "No Operation", "nop",
     "Do nothing and advance to the next instruction"},
    {"brk", InstructionTarget::Any, "Breakpoint", "brk",
     "Raise a breakpoint trap"},
    {"sys", InstructionTarget::Any, "System Hypercall", "sys",
     "Make a host hypercall for a system service"},
    {"ei", InstructionTarget::Any, "Enable Interrupts", "ei",
     "Set the interrupt enable flag"},
    {"di", InstructionTarget::Any, "Disable Interrupts", "di",
     "Clear the interrupt enable flag"},
    {"halt", InstructionTarget::Any, "Halt", "halt",
     "Stop execution and halt the machine"},
    {"iret", InstructionTarget::Any, "Interrupt Return", "iret",
     "Return from a trap by restoring the saved context"},
    {"rdcycle", InstructionTarget::Any, "Read Cycle Counter", "rdcycle",
     "Read the low word of the cycle counter into R2"},
    {"syscall", InstructionTarget::Any, "System Call", "syscall",
     "Trap to the kernel through the system call vector"},
    {"ret", InstructionTarget::Any, "Return", "ret",
     "Return from the current call by popping PC from the stack"},

    // Data movement and conversion.
    {"mov", InstructionTarget::Any, "Move", "mov <dest>, <src>",
     "Move the value from src into dest"},
    {"ld", InstructionTarget::Any, "Load", "ld <dest>, <src>",
     "Load into dest the value from src"},
    {"st", InstructionTarget::Any, "Store", "st <dest>, <src>",
     "Store into dest the value from src"},
    {"ldbu", InstructionTarget::Any, "Load Byte Unsigned", "ldbu <dest>, <src>",
     "Load into dest the zero-extended byte from src"},
    {"ldbs", InstructionTarget::Any, "Load Byte Signed", "ldbs <dest>, <src>",
     "Load into dest the sign-extended byte from src"},
    {"stb", InstructionTarget::Any, "Store Byte", "stb <dest>, <src>",
     "Store into dest the low byte of src"},
    {"ldhu", InstructionTarget::Any, "Load Halfword Unsigned", "ldhu <dest>, <src>",
     "Load into dest the zero-extended halfword from src"},
    {"ldhs", InstructionTarget::Any, "Load Halfword Signed", "ldhs <dest>, <src>",
     "Load into dest the sign-extended halfword from src"},
    {"sth", InstructionTarget::Any, "Store Halfword", "sth <dest>, <src>",
     "Store into dest the low halfword of src"},
    {"lea", InstructionTarget::Any, "Load Effective Address", "lea <dest>, <src>",
     "Load into dest the effective address computed from src"},
    {"push", InstructionTarget::Any, "Push", "push <src>",
     "Push the register or register mask src onto the stack"},
    {"pop", InstructionTarget::Any, "Pop", "pop <dest>",
     "Pop the register or register mask dest from the stack"},
    {"inc", InstructionTarget::Any, "Increment", "inc <dest>",
     "Increment dest by one and set flags"},
    {"dec", InstructionTarget::Any, "Decrement", "dec <dest>",
     "Decrement dest by one and set flags"},
    {"neg", InstructionTarget::Any, "Negate", "neg <dest>",
     "Negate dest and set flags"},
    {"not", InstructionTarget::Any, "Bitwise NOT", "not <dest>",
     "Invert the bits of dest and set flags"},
    {"sxtb", InstructionTarget::Any, "Sign Extend Byte", "sxtb <dest>",
     "Replace dest with its sign-extended low byte"},
    {"sxth", InstructionTarget::Any, "Sign Extend Halfword", "sxth <dest>",
     "Replace dest with its sign-extended low halfword"},
    {"clr", InstructionTarget::Any, "Clear", "clr <dest>",
     "Clear dest to zero; alias for mov dest, R0"},

    // Integer arithmetic, logic and shifts.
    {"add", InstructionTarget::Any, "Add", "add <dest>, <src>",
     "Add src to dest and set flags"},
    {"addc", InstructionTarget::Any, "Add with Carry", "addc <dest>, <src>",
     "Add src and the carry flag to dest"},
    {"sub", InstructionTarget::Any, "Subtract", "sub <dest>, <src>",
     "Subtract src from dest and set flags"},
    {"subb", InstructionTarget::Any, "Subtract with Borrow", "subb <dest>, <src>",
     "Subtract src and the carry flag from dest"},
    {"cmp", InstructionTarget::Any, "Compare", "cmp <dest>, <src>",
     "Compare dest with src and set flags without writing dest"},
    {"and", InstructionTarget::Any, "Bitwise AND", "and <dest>, <src>",
     "Bitwise AND src into dest and set flags"},
    {"or", InstructionTarget::Any, "Bitwise OR", "or <dest>, <src>",
     "Bitwise OR src into dest and set flags"},
    {"xor", InstructionTarget::Any, "Bitwise XOR", "xor <dest>, <src>",
     "Bitwise XOR src into dest and set flags"},
    {"mul", InstructionTarget::Any, "Multiply", "mul <dest>, <src>",
     "Multiply dest by src and keep the low half of the product"},
    {"mulh", InstructionTarget::Any, "Multiply High", "mulh <dest>, <src>",
     "Multiply dest by src as signed and keep the high half of the product"},
    {"div", InstructionTarget::Any, "Divide Unsigned", "div <dest>, <src>",
     "Divide dest by src as unsigned and keep the quotient"},
    {"divs", InstructionTarget::Any, "Divide Signed", "divs <dest>, <src>",
     "Divide dest by src as signed and keep the quotient"},
    {"shl", InstructionTarget::Any, "Shift Left Logical", "shl <dest>, <src>",
     "Shift dest left by src bits and set flags"},
    {"shr", InstructionTarget::Any, "Shift Right Logical", "shr <dest>, <src>",
     "Shift dest right by src bits with zero fill and set flags"},
    {"sar", InstructionTarget::Any, "Shift Right Arithmetic", "sar <dest>, <src>",
     "Shift dest right by src bits with sign fill and set flags"},

    // Branches. A displacement is relative to the address of the next
    // instruction, which is why the descriptions say PC + offset.
    {"jmp", InstructionTarget::Any, "Jump", "jmp <target>",
     "Jump to target by setting PC"},
    {"call", InstructionTarget::Any, "Call", "call <target>",
     "Push the return address and jump to target"},
    {"bra", InstructionTarget::Any, "Branch Always", "bra <offset>",
     "Branch Always to PC + offset"},
    {"beq", InstructionTarget::Any, "Branch Equal", "beq <offset>",
     "Branch Equal to PC + offset"},
    {"bne", InstructionTarget::Any, "Branch Not Equal", "bne <offset>",
     "Branch Not Equal to PC + offset"},
    {"bcs", InstructionTarget::Any, "Branch Carry Set", "bcs <offset>",
     "Branch Carry Set to PC + offset"},
    {"bcc", InstructionTarget::Any, "Branch Carry Clear", "bcc <offset>",
     "Branch Carry Clear to PC + offset"},
    {"bmi", InstructionTarget::Any, "Branch Negative", "bmi <offset>",
     "Branch Negative to PC + offset"},
    {"bpl", InstructionTarget::Any, "Branch Positive or Zero", "bpl <offset>",
     "Branch Positive or Zero to PC + offset"},
    {"bvs", InstructionTarget::Any, "Branch Overflow Set", "bvs <offset>",
     "Branch Overflow Set to PC + offset"},
    {"bvc", InstructionTarget::Any, "Branch Overflow Clear", "bvc <offset>",
     "Branch Overflow Clear to PC + offset"},
    {"bhi", InstructionTarget::Any, "Branch Unsigned Higher", "bhi <offset>",
     "Branch Unsigned Higher to PC + offset"},
    {"bls", InstructionTarget::Any, "Branch Unsigned Lower or Same", "bls <offset>",
     "Branch Unsigned Lower or Same to PC + offset"},
    {"bge", InstructionTarget::Any, "Branch Signed Greater or Equal", "bge <offset>",
     "Branch Signed Greater or Equal to PC + offset"},
    {"blt", InstructionTarget::Any, "Branch Signed Less Than", "blt <offset>",
     "Branch Signed Less Than to PC + offset"},
    {"bgt", InstructionTarget::Any, "Branch Signed Greater Than", "bgt <offset>",
     "Branch Signed Greater Than to PC + offset"},
    {"ble", InstructionTarget::Any, "Branch Signed Less or Equal", "ble <offset>",
     "Branch Signed Less or Equal to PC + offset"},
    {"seteq", InstructionTarget::Any, "Set if Equal", "seteq <dest>",
     "Set dest to 1 when Equal, otherwise 0"},
    {"setne", InstructionTarget::Any, "Set if Not Equal", "setne <dest>",
     "Set dest to 1 when Not Equal, otherwise 0"},
    {"setcs", InstructionTarget::Any, "Set if Carry Set", "setcs <dest>",
     "Set dest to 1 when Carry Set, otherwise 0"},
    {"setcc", InstructionTarget::Any, "Set if Carry Clear", "setcc <dest>",
     "Set dest to 1 when Carry Clear, otherwise 0"},
    {"setmi", InstructionTarget::Any, "Set if Negative", "setmi <dest>",
     "Set dest to 1 when Negative, otherwise 0"},
    {"setpl", InstructionTarget::Any, "Set if Positive or Zero", "setpl <dest>",
     "Set dest to 1 when Positive or Zero, otherwise 0"},
    {"setvs", InstructionTarget::Any, "Set if Overflow Set", "setvs <dest>",
     "Set dest to 1 when Overflow Set, otherwise 0"},
    {"setvc", InstructionTarget::Any, "Set if Overflow Clear", "setvc <dest>",
     "Set dest to 1 when Overflow Clear, otherwise 0"},
    {"sethi", InstructionTarget::Any, "Set if Unsigned Higher", "sethi <dest>",
     "Set dest to 1 when Unsigned Higher, otherwise 0"},
    {"setls", InstructionTarget::Any, "Set if Unsigned Lower or Same", "setls <dest>",
     "Set dest to 1 when Unsigned Lower or Same, otherwise 0"},
    {"setge", InstructionTarget::Any, "Set if Signed Greater or Equal", "setge <dest>",
     "Set dest to 1 when Signed Greater or Equal, otherwise 0"},
    {"setlt", InstructionTarget::Any, "Set if Signed Less Than", "setlt <dest>",
     "Set dest to 1 when Signed Less Than, otherwise 0"},
    {"setgt", InstructionTarget::Any, "Set if Signed Greater Than", "setgt <dest>",
     "Set dest to 1 when Signed Greater Than, otherwise 0"},
    {"setle", InstructionTarget::Any, "Set if Signed Less or Equal", "setle <dest>",
     "Set dest to 1 when Signed Less or Equal, otherwise 0"},

    // Frames.
    {"enter", InstructionTarget::Any, "Enter Frame", "enter #frame, #mask",
     "Enter a stack frame of frame bytes, saving FP and the registers in mask"},
    {"leave", InstructionTarget::Any, "Leave Frame", "leave #mask",
     "Leave the stack frame, restoring the registers in mask and FP"},

    // Floating point (kr216 and kr232 share binary64 operations). FLD/FST and
    // FLDS/FSTS name the FP register first in the disassembly text, so the
    // signature keeps the value before the memory destination for stores.
    {"fadd", InstructionTarget::Any, "Floating Point Add", "fadd <dest>, <src>",
     "Add src to dest as binary64 floating point"},
    {"fsub", InstructionTarget::Any, "Floating Point Subtract", "fsub <dest>, <src>",
     "Subtract src from dest as binary64 floating point"},
    {"fmul", InstructionTarget::Any, "Floating Point Multiply", "fmul <dest>, <src>",
     "Multiply dest by src as binary64 floating point"},
    {"fdiv", InstructionTarget::Any, "Floating Point Divide", "fdiv <dest>, <src>",
     "Divide dest by src as binary64 floating point"},
    {"fneg", InstructionTarget::Any, "Floating Point Negate", "fneg <dest>",
     "Flip the sign bit of dest"},
    {"fabs", InstructionTarget::Any, "Floating Point Absolute Value", "fabs <dest>",
     "Clear the sign bit of dest"},
    {"fsqrt", InstructionTarget::Any, "Floating Point Square Root", "fsqrt <dest>",
     "Replace dest with its correctly rounded square root"},
    {"fmov", InstructionTarget::Any, "Move Floating Point", "fmov <dest>, <src>",
     "Copy the full 64 bits of src into dest"},
    {"fcmp", InstructionTarget::Any, "Compare Floating Point", "fcmp <src1>, <src2>",
     "Compare src1 with src2 as binary64 and set the flags"},
    {"frnd", InstructionTarget::Any, "Round Floating Point", "frnd <dest>",
     "Round dest to binary32 precision and widen it back to binary64"},
    {"fld", InstructionTarget::Any, "Floating Point Load Double", "fld <dest>, <src>",
     "Load eight bytes from src into floating point register dest"},
    {"fst", InstructionTarget::Any, "Floating Point Store Double", "fst <src>, <dest>",
     "Store the eight-byte floating point value src into memory at dest"},
    {"flds", InstructionTarget::Any, "Floating Point Load Single", "flds <dest>, <src>",
     "Load four bytes from src, widen binary32 to binary64 and write dest"},
    {"fsts", InstructionTarget::Any, "Floating Point Store Single", "fsts <src>, <dest>",
     "Narrow the binary64 value src to binary32 and store it at dest"},
    {"i2f", InstructionTarget::Any, "Integer to Float", "i2f <dest>, <src>",
     "Convert src from a signed integer to binary64 floating point in dest"},
    {"u2f", InstructionTarget::Any, "Unsigned Integer to Float", "u2f <dest>, <src>",
     "Convert src from an unsigned integer to binary64 floating point in dest"},
    {"f2i", InstructionTarget::Any, "Float to Integer", "f2i <dest>, <src>",
     "Convert src from binary64 floating point to a signed integer in dest"},
    {"f2u", InstructionTarget::Any, "Float to Unsigned Integer", "f2u <dest>, <src>",
     "Convert src from binary64 floating point to an unsigned integer in dest"},
    {"fpush", InstructionTarget::Any, "Push Floating Point", "fpush <src>",
     "Push the eight-byte floating point value src onto the stack"},
    {"fpop", InstructionTarget::Any, "Pop Floating Point", "fpop <dest>",
     "Pop the stack into floating point register dest"},

    // Invalid-encoding fallbacks the adapters render instead of guessing.
    {".byte", InstructionTarget::Any, "Invalid Instruction Byte", ".byte <value>",
     "Reserved or invalid instruction encoding, displayed as one raw byte"},
    {".word", InstructionTarget::Any, "Invalid Instruction Word", ".word <value>",
     "Reserved or invalid instruction encoding, displayed as one raw 32-bit word"},

    // ---------------------------------------------------------------------
    // kr32: uppercase mnemonics and flat FP mnemonics
    // ---------------------------------------------------------------------

    // Data movement.
    {"mov", InstructionTarget::Kr32, "Move", "MOV <dest>, <src>",
     "Move the value from src into dest"},
    {"load", InstructionTarget::Kr32, "Load Word", "LOAD <dest>, <src>",
     "Load into dest the 32-bit word from src"},
    {"store", InstructionTarget::Kr32, "Store Word", "STORE <dest>, <src>",
     "Store into dest the 32-bit word from src"},
    {"load8u", InstructionTarget::Kr32, "Load Byte Unsigned", "LOAD8U <dest>, <src>",
     "Load into dest the zero-extended byte from src"},
    {"load8s", InstructionTarget::Kr32, "Load Byte Signed", "LOAD8S <dest>, <src>",
     "Load into dest the sign-extended byte from src"},
    {"load16u", InstructionTarget::Kr32, "Load Halfword Unsigned", "LOAD16U <dest>, <src>",
     "Load into dest the zero-extended halfword from src"},
    {"load16s", InstructionTarget::Kr32, "Load Halfword Signed", "LOAD16S <dest>, <src>",
     "Load into dest the sign-extended halfword from src"},
    {"store8", InstructionTarget::Kr32, "Store Byte", "STORE8 <dest>, <src>",
     "Store into dest the low byte of src"},
    {"store16", InstructionTarget::Kr32, "Store Halfword", "STORE16 <dest>, <src>",
     "Store into dest the low halfword of src"},
    {"lea", InstructionTarget::Kr32, "Load Effective Address", "LEA <dest>, <src>",
     "Load into dest the effective address computed from src"},

    // Indexed memory (disassembler-only in kr32).
    {"loadx", InstructionTarget::Kr32, "Load Indexed Word", "LOADX <dest>, <src>",
     "Load into dest the 32-bit word from the indexed address src"},
    {"storex", InstructionTarget::Kr32, "Store Indexed Word", "STOREX <dest>, <src>",
     "Store into the indexed address dest the 32-bit word from src"},
    {"load8ux", InstructionTarget::Kr32, "Load Indexed Byte Unsigned", "LOAD8UX <dest>, <src>",
     "Load into dest the zero-extended byte from the indexed address src"},
    {"load8sx", InstructionTarget::Kr32, "Load Indexed Byte Signed", "LOAD8SX <dest>, <src>",
     "Load into dest the sign-extended byte from the indexed address src"},
    {"load16ux", InstructionTarget::Kr32, "Load Indexed Halfword Unsigned", "LOAD16UX <dest>, <src>",
     "Load into dest the zero-extended halfword from the indexed address src"},
    {"load16sx", InstructionTarget::Kr32, "Load Indexed Halfword Signed", "LOAD16SX <dest>, <src>",
     "Load into dest the sign-extended halfword from the indexed address src"},
    {"store8x", InstructionTarget::Kr32, "Store Indexed Byte", "STORE8X <dest>, <src>",
     "Store into the indexed address dest the low byte of src"},
    {"store16x", InstructionTarget::Kr32, "Store Indexed Halfword", "STORE16X <dest>, <src>",
     "Store into the indexed address dest the low halfword of src"},

    // Integer arithmetic and logic.
    {"slt", InstructionTarget::Kr32, "Set Less Than Signed", "SLT <dest>, <src1>, <src2>",
     "Set dest to 1 when src1 is less than src2 as signed, otherwise 0"},
    {"sltu", InstructionTarget::Kr32, "Set Less Than Unsigned", "SLTU <dest>, <src1>, <src2>",
     "Set dest to 1 when src1 is less than src2 as unsigned, otherwise 0"},
    {"add", InstructionTarget::Kr32, "Add", "ADD <dest>, <src1>, <src2>",
     "Add src1 and src2 and write the result to dest"},
    {"sub", InstructionTarget::Kr32, "Subtract", "SUB <dest>, <src1>, <src2>",
     "Subtract src2 from src1 and write the result to dest"},
    {"mul", InstructionTarget::Kr32, "Multiply Low", "MUL <dest>, <src1>, <src2>",
     "Multiply src1 by src2 and write the low word of the product to dest"},
    {"mulh", InstructionTarget::Kr32, "Multiply Signed High", "MULH <dest>, <src1>, <src2>",
     "Multiply src1 by src2 as signed and write the high word of the product to dest"},
    {"mulhu", InstructionTarget::Kr32, "Multiply Unsigned High", "MULHU <dest>, <src1>, <src2>",
     "Multiply src1 by src2 as unsigned and write the high word of the product to dest"},
    {"div", InstructionTarget::Kr32, "Divide Unsigned", "DIV <dest>, <src1>, <src2>",
     "Divide src1 by src2 as unsigned and write the quotient to dest"},
    {"divs", InstructionTarget::Kr32, "Divide Signed", "DIVS <dest>, <src1>, <src2>",
     "Divide src1 by src2 as signed and write the quotient to dest"},
    {"mod", InstructionTarget::Kr32, "Remainder Unsigned", "MOD <dest>, <src1>, <src2>",
     "Take src1 modulo src2 as unsigned and write the remainder to dest"},
    {"mods", InstructionTarget::Kr32, "Remainder Signed", "MODS <dest>, <src1>, <src2>",
     "Take src1 modulo src2 as signed and write the remainder to dest"},
    {"cmp", InstructionTarget::Kr32, "Compare", "CMP <src1>, <src2>",
     "Compare src1 with src2 and set flags without writing a register"},
    {"and", InstructionTarget::Kr32, "Bitwise AND", "AND <dest>, <src1>, <src2>",
     "Bitwise AND src1 with src2 and write the result to dest"},
    {"or", InstructionTarget::Kr32, "Bitwise OR", "OR <dest>, <src1>, <src2>",
     "Bitwise OR src1 with src2 and write the result to dest"},
    {"xor", InstructionTarget::Kr32, "Bitwise XOR", "XOR <dest>, <src1>, <src2>",
     "Bitwise XOR src1 with src2 and write the result to dest"},
    {"not", InstructionTarget::Kr32, "Bitwise NOT", "NOT <dest>, <src>",
     "Invert the bits of src and write the result to dest"},
    {"neg", InstructionTarget::Kr32, "Negate", "NEG <dest>, <src>",
     "Negate src and write the result to dest"},
    {"shl", InstructionTarget::Kr32, "Shift Left Logical", "SHL <dest>, <src1>, <src2>",
     "Shift src1 left by src2 bits and write the result to dest"},
    {"shr", InstructionTarget::Kr32, "Shift Right Logical", "SHR <dest>, <src1>, <src2>",
     "Shift src1 right by src2 bits with zero fill and write the result to dest"},
    {"sar", InstructionTarget::Kr32, "Shift Right Arithmetic", "SAR <dest>, <src1>, <src2>",
     "Shift src1 right by src2 bits with sign fill and write the result to dest"},
    {"rol", InstructionTarget::Kr32, "Rotate Left", "ROL <dest>, <src1>, <src2>",
     "Rotate src1 left by src2 bits and write the result to dest"},
    {"ror", InstructionTarget::Kr32, "Rotate Right", "ROR <dest>, <src1>, <src2>",
     "Rotate src1 right by src2 bits and write the result to dest"},

    // Branches. Conditions 14 and 15 disassemble as JMP (always) and J?? (never).
    {"jmp", InstructionTarget::Kr32, "Jump", "JMP <target>",
     "Jump to target by setting PC"},
    {"jz", InstructionTarget::Kr32, "Jump if Zero", "JZ <target>",
     "Jump to target when Z = 1"},
    {"jnz", InstructionTarget::Kr32, "Jump if Not Zero", "JNZ <target>",
     "Jump to target when Z = 0"},
    {"jcs", InstructionTarget::Kr32, "Jump if Carry Set", "JCS <target>",
     "Jump to target when C = 1"},
    {"jnc", InstructionTarget::Kr32, "Jump if Carry Clear", "JNC <target>",
     "Jump to target when C = 0"},
    {"jmi", InstructionTarget::Kr32, "Jump if Negative", "JMI <target>",
     "Jump to target when N = 1"},
    {"jpl", InstructionTarget::Kr32, "Jump if Positive or Zero", "JPL <target>",
     "Jump to target when N = 0"},
    {"jvs", InstructionTarget::Kr32, "Jump if Overflow Set", "JVS <target>",
     "Jump to target when V = 1"},
    {"jvc", InstructionTarget::Kr32, "Jump if Overflow Clear", "JVC <target>",
     "Jump to target when V = 0"},
    {"jhi", InstructionTarget::Kr32, "Jump if Unsigned Higher", "JHI <target>",
     "Jump to target when C = 1 and Z = 0"},
    {"jls", InstructionTarget::Kr32, "Jump if Unsigned Lower or Same", "JLS <target>",
     "Jump to target when C = 0 or Z = 1"},
    {"jge", InstructionTarget::Kr32, "Jump if Signed Greater or Equal", "JGE <target>",
     "Jump to target when N = V"},
    {"jlt", InstructionTarget::Kr32, "Jump if Signed Less Than", "JLT <target>",
     "Jump to target when N != V"},
    {"jgt", InstructionTarget::Kr32, "Jump if Signed Greater Than", "JGT <target>",
     "Jump to target when Z = 0 and N = V"},
    {"jle", InstructionTarget::Kr32, "Jump if Signed Less or Equal", "JLE <target>",
     "Jump to target when Z = 1 or N != V"},
    {"j??", InstructionTarget::Kr32, "Jump if Invalid Condition", "J?? <target>",
     "Reserved condition 15; the jump is never taken"},
    {"call", InstructionTarget::Kr32, "Call", "CALL <target>",
     "Push the return address and jump to target"},
    {"ret", InstructionTarget::Kr32, "Return", "RET",
     "Return from the current call by popping PC from the stack"},
    // Documented assembler aliases for conditions 1 and 3. The disassembler
    // prints the canonical JNZ/JNC spellings above.
    {"jcc", InstructionTarget::Kr32, "Jump if Carry Clear", "JCC <target>",
     "Alias for JNC: jump to target when C = 0"},
    {"jne", InstructionTarget::Kr32, "Jump if Not Equal", "JNE <target>",
     "Alias for JNZ: jump to target when Z = 0"},

    // Stack and system.
    {"push", InstructionTarget::Kr32, "Push", "PUSH <src>",
     "Push src onto the stack"},
    {"pop", InstructionTarget::Kr32, "Pop", "POP <dest>",
     "Pop from the stack into dest"},
    {"pushr", InstructionTarget::Kr32, "Push Register File", "PUSHR",
     "Push R1 through R15 onto the stack"},
    {"popr", InstructionTarget::Kr32, "Pop Register File", "POPR",
     "Pop R15 through R1 from the stack"},
    {"pushfp", InstructionTarget::Kr32, "Push Floating Point Context", "PUSHFP",
     "Push all sixteen floating point registers onto the stack"},
    {"popfp", InstructionTarget::Kr32, "Pop Floating Point Context", "POPFP",
     "Pop all sixteen floating point registers from the stack"},
    {"adjsp", InstructionTarget::Kr32, "Adjust Stack Pointer", "ADJSP <offset>",
     "Add offset to SP"},
    {"setsp", InstructionTarget::Kr32, "Set Stack Pointer", "SETSP <src>",
     "Set SP to src"},
    {"int", InstructionTarget::Kr32, "Software Interrupt", "INT <vector>",
     "Raise the software interrupt vector and advance PC first"},
    {"syscall", InstructionTarget::Kr32, "System Call", "SYSCALL <vector>",
     "Call the host service for vector and advance PC first"},
    {"iret", InstructionTarget::Kr32, "Interrupt Return", "IRET",
     "Return from a trap by restoring the saved context"},
    {"halt", InstructionTarget::Kr32, "Halt", "HALT",
     "Stop execution and halt the core"},
    {"brk", InstructionTarget::Kr32, "Breakpoint", "BRK",
     "Raise a breakpoint exception and advance PC first"},
    {"nop", InstructionTarget::Kr32, "No Operation", "NOP",
     "Do nothing and advance to the next instruction"},
    {"fence", InstructionTarget::Kr32, "Memory Fence", "FENCE",
     "Order memory accesses; a no-op under sequential consistency"},
    {"rdcr", InstructionTarget::Kr32, "Read Control Register", "RDCR <dest>, <control>",
     "Read control register CRn into dest"},
    {"wrcr", InstructionTarget::Kr32, "Write Control Register", "WRCR <control>, <src>",
     "Write src into control register CRn"},
    {"rdsp", InstructionTarget::Kr32, "Read Transform Stack Pointer", "RDSP <dest>",
     "Read the transform stack pointer into dest"},
    {"wrsp", InstructionTarget::Kr32, "Write Transform Stack Pointer", "WRSP <src>",
     "Write src into the transform stack pointer"},

    // Atomics.
    {"ll", InstructionTarget::Kr32, "Load Linked", "LL <dest>, <src>",
     "Load a word from src into dest and set the core's reservation on it"},
    {"sc", InstructionTarget::Kr32, "Store Conditional", "SC <dest>, <src>",
     "Store src at dest only when the reservation still holds and set Z on success"},

    // FP and tile memory.
    {"fload.w", InstructionTarget::Kr32, "Load Single", "FLOAD.W <dest>, <src>",
     "Load a single-precision float from src into dest, clearing the upper half"},
    {"fload.d", InstructionTarget::Kr32, "Load Double", "FLOAD.D <dest>, <src>",
     "Load a double-precision float from src into dest"},
    {"fstore.w", InstructionTarget::Kr32, "Store Single", "FSTORE.W <dest>, <src>",
     "Store the low 32 bits of src into memory at dest"},
    {"fstore.d", InstructionTarget::Kr32, "Store Double", "FSTORE.D <dest>, <src>",
     "Store the double-precision float src into memory at dest"},
    {"mload", InstructionTarget::Kr32, "Load Tile", "MLOAD <dest>, <src>",
     "Load a 4x4 tile from src into tile register dest, with an optional row stride"},
    {"vload", InstructionTarget::Kr32, "Load Vector", "VLOAD <dest>, <src>",
     "Load row 0 of tile dest from src and clear rows 1 through 3"},
    {"mstore", InstructionTarget::Kr32, "Store Tile", "MSTORE <dest>, <src>",
     "Store tile src into memory at dest, with an optional row stride"},
    {"vstore", InstructionTarget::Kr32, "Store Vector", "VSTORE <dest>, <src>",
     "Store row 0 of tile src into memory at dest"},

    // FP escape: arithmetic and comparisons, .S and .D forms.
    {"fadd.s", InstructionTarget::Kr32, "Floating Point Add Single", "FADD.S <dest>, <src1>, <src2>",
     "Add src1 and src2 as single precision and write the result to dest"},
    {"fadd.d", InstructionTarget::Kr32, "Floating Point Add Double", "FADD.D <dest>, <src1>, <src2>",
     "Add src1 and src2 as double precision and write the result to dest"},
    {"fsub.s", InstructionTarget::Kr32, "Floating Point Subtract Single", "FSUB.S <dest>, <src1>, <src2>",
     "Subtract src2 from src1 as single precision and write the result to dest"},
    {"fsub.d", InstructionTarget::Kr32, "Floating Point Subtract Double", "FSUB.D <dest>, <src1>, <src2>",
     "Subtract src2 from src1 as double precision and write the result to dest"},
    {"fmul.s", InstructionTarget::Kr32, "Floating Point Multiply Single", "FMUL.S <dest>, <src1>, <src2>",
     "Multiply src1 by src2 as single precision and write the result to dest"},
    {"fmul.d", InstructionTarget::Kr32, "Floating Point Multiply Double", "FMUL.D <dest>, <src1>, <src2>",
     "Multiply src1 by src2 as double precision and write the result to dest"},
    {"fdiv.s", InstructionTarget::Kr32, "Floating Point Divide Single", "FDIV.S <dest>, <src1>, <src2>",
     "Divide src1 by src2 as single precision and write the result to dest"},
    {"fdiv.d", InstructionTarget::Kr32, "Floating Point Divide Double", "FDIV.D <dest>, <src1>, <src2>",
     "Divide src1 by src2 as double precision and write the result to dest"},
    {"fsqrt.s", InstructionTarget::Kr32, "Floating Point Square Root Single", "FSQRT.S <dest>, <src>",
     "Take the square root of src as single precision and write the result to dest"},
    {"fsqrt.d", InstructionTarget::Kr32, "Floating Point Square Root Double", "FSQRT.D <dest>, <src>",
     "Take the square root of src as double precision and write the result to dest"},
    {"fmin.s", InstructionTarget::Kr32, "Floating Point Minimum Single", "FMIN.S <dest>, <src1>, <src2>",
     "Write the smaller of src1 and src2 as single precision to dest"},
    {"fmin.d", InstructionTarget::Kr32, "Floating Point Minimum Double", "FMIN.D <dest>, <src1>, <src2>",
     "Write the smaller of src1 and src2 as double precision to dest"},
    {"fmax.s", InstructionTarget::Kr32, "Floating Point Maximum Single", "FMAX.S <dest>, <src1>, <src2>",
     "Write the larger of src1 and src2 as single precision to dest"},
    {"fmax.d", InstructionTarget::Kr32, "Floating Point Maximum Double", "FMAX.D <dest>, <src1>, <src2>",
     "Write the larger of src1 and src2 as double precision to dest"},
    {"fabs.s", InstructionTarget::Kr32, "Floating Point Absolute Value Single", "FABS.S <dest>, <src>",
     "Clear the sign bit of src as single precision and write it to dest"},
    {"fabs.d", InstructionTarget::Kr32, "Floating Point Absolute Value Double", "FABS.D <dest>, <src>",
     "Clear the sign bit of src as double precision and write it to dest"},
    {"fneg.s", InstructionTarget::Kr32, "Floating Point Negate Single", "FNEG.S <dest>, <src>",
     "Flip the sign bit of src as single precision and write it to dest"},
    {"fneg.d", InstructionTarget::Kr32, "Floating Point Negate Double", "FNEG.D <dest>, <src>",
     "Flip the sign bit of src as double precision and write it to dest"},
    {"feq.s", InstructionTarget::Kr32, "Floating Point Compare Equal Single", "FEQ.S <dest>, <src1>, <src2>",
     "Set dest to 1 when src1 equals src2 as single precision, otherwise 0"},
    {"feq.d", InstructionTarget::Kr32, "Floating Point Compare Equal Double", "FEQ.D <dest>, <src1>, <src2>",
     "Set dest to 1 when src1 equals src2 as double precision, otherwise 0"},
    {"flt.s", InstructionTarget::Kr32, "Floating Point Compare Less Than Single", "FLT.S <dest>, <src1>, <src2>",
     "Set dest to 1 when src1 is less than src2 as single precision, otherwise 0"},
    {"flt.d", InstructionTarget::Kr32, "Floating Point Compare Less Than Double", "FLT.D <dest>, <src1>, <src2>",
     "Set dest to 1 when src1 is less than src2 as double precision, otherwise 0"},
    {"fle.s", InstructionTarget::Kr32, "Floating Point Compare Less or Equal Single", "FLE.S <dest>, <src1>, <src2>",
     "Set dest to 1 when src1 is less than or equal to src2 as single precision, otherwise 0"},
    {"fle.d", InstructionTarget::Kr32, "Floating Point Compare Less or Equal Double", "FLE.D <dest>, <src1>, <src2>",
     "Set dest to 1 when src1 is less than or equal to src2 as double precision, otherwise 0"},

    // FP escape: conversions and moves.
    {"fcvt.s.d", InstructionTarget::Kr32, "Convert Double to Single", "FCVT.S.D <dest>, <src>",
     "Convert src from double precision to single precision and write it to dest"},
    {"fcvt.d.s", InstructionTarget::Kr32, "Convert Single to Double", "FCVT.D.S <dest>, <src>",
     "Convert src from single precision to double precision and write it to dest"},
    {"fcvt.w.s", InstructionTarget::Kr32, "Convert Single to Signed Integer", "FCVT.W.S <dest>, <src>",
     "Convert src from single precision to a signed 32-bit integer in dest"},
    {"fcvt.wu.s", InstructionTarget::Kr32, "Convert Single to Unsigned Integer", "FCVT.WU.S <dest>, <src>",
     "Convert src from single precision to an unsigned 32-bit integer in dest"},
    {"fcvt.s.w", InstructionTarget::Kr32, "Convert Signed Integer to Single", "FCVT.S.W <dest>, <src>",
     "Convert src from a signed 32-bit integer to single precision in dest"},
    {"fcvt.s.wu", InstructionTarget::Kr32, "Convert Unsigned Integer to Single", "FCVT.S.WU <dest>, <src>",
     "Convert src from an unsigned 32-bit integer to single precision in dest"},
    {"fcvt.w.d", InstructionTarget::Kr32, "Convert Double to Signed Integer", "FCVT.W.D <dest>, <src>",
     "Convert src from double precision to a signed 32-bit integer in dest"},
    {"fcvt.wu.d", InstructionTarget::Kr32, "Convert Double to Unsigned Integer", "FCVT.WU.D <dest>, <src>",
     "Convert src from double precision to an unsigned 32-bit integer in dest"},
    {"fcvt.d.w", InstructionTarget::Kr32, "Convert Signed Integer to Double", "FCVT.D.W <dest>, <src>",
     "Convert src from a signed 32-bit integer to double precision in dest"},
    {"fcvt.d.wu", InstructionTarget::Kr32, "Convert Unsigned Integer to Double", "FCVT.D.WU <dest>, <src>",
     "Convert src from an unsigned 32-bit integer to double precision in dest"},
    {"fmv.w.x", InstructionTarget::Kr32, "Move Word to Floating Point", "FMV.W.X <dest>, <src>",
     "Copy the low 32 bits of src into floating point register dest and clear the upper half"},
    {"fmv.x.w", InstructionTarget::Kr32, "Move Word from Floating Point", "FMV.X.W <dest>, <src>",
     "Copy the low 32 bits of floating point register src into dest"},
    {"fmov", InstructionTarget::Kr32, "Move Floating Point", "FMOV <dest>, <src>",
     "Copy the full 64 bits of src into dest"},

    // Matrix / tile escape.
    {"mmul", InstructionTarget::Kr32, "Matrix Multiply", "MMUL <dest>, <src1>, <src2>",
     "Multiply tile src1 by tile src2 and write the result to dest"},
    {"mmac", InstructionTarget::Kr32, "Matrix Multiply Accumulate", "MMAC <dest>, <src1>, <src2>",
     "Add the product of tile src1 and tile src2 to dest"},
    {"mvec", InstructionTarget::Kr32, "Matrix Vector Multiply", "MVEC <dest>, <src1>, <src2>",
     "Multiply tile src1 by vector src2 and write the result to dest"},
    {"mtrans", InstructionTarget::Kr32, "Matrix Transpose", "MTRANS <dest>, <src>",
     "Transpose tile src and write the result to dest"},
    {"vdot", InstructionTarget::Kr32, "Vector Dot Product", "VDOT <dest>, <src1>, <src2>",
     "Write the dot product of tile src1 and tile src2 into floating point register dest"},
    {"mpush", InstructionTarget::Kr32, "Push Tile", "MPUSH <src>",
     "Push tile src onto the transform stack"},
    {"mpop", InstructionTarget::Kr32, "Pop Tile", "MPOP <dest>",
     "Pop a tile from the transform stack into dest"},
    {"mdrop", InstructionTarget::Kr32, "Drop Tile", "MDROP",
     "Discard the top tile on the transform stack"},

    // Byte / bit escape.
    {"bswap", InstructionTarget::Kr32, "Byte Swap", "BSWAP <dest>, <src>",
     "Reverse the four bytes of src and write the result to dest"},
    {"bfx", InstructionTarget::Kr32, "Bit Field Extract", "BFX <dest>, <src>, <lsb>, <width>",
     "Extract a bit field of width bits starting at lsb from src and write it to dest"},
    {"bfi", InstructionTarget::Kr32, "Bit Field Insert", "BFI <dest>, <src>, <lsb>, <width>",
     "Insert a bit field of width bits from src into dest starting at lsb"},
    {"clz", InstructionTarget::Kr32, "Count Leading Zeros", "CLZ <dest>, <src>",
     "Count the leading zero bits of src and write the count to dest"},
    {"ctz", InstructionTarget::Kr32, "Count Trailing Zeros", "CTZ <dest>, <src>",
     "Count the trailing zero bits of src and write the count to dest"},
    {"popcnt", InstructionTarget::Kr32, "Population Count", "POPCNT <dest>, <src>",
     "Count the set bits of src and write the count to dest"},
    {"bitop?", InstructionTarget::Kr32, "Reserved Bit Operation", "BITOP?",
     "Reserved byte and bit operation encoding; the machine raises an illegal instruction"},

    // Directive alias the kr32 assembler accepts for the raw-word fallback.
    {".long", InstructionTarget::Kr32, "Invalid Instruction Word", ".long <value>",
     "Alias for .word: reserved or invalid instruction encoding shown as one raw 32-bit word"},
};

std::string normalized(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    std::string key;
    key.reserve(end - begin);
    for (std::size_t index = begin; index < end; ++index) {
        key.push_back(static_cast<char>(
            std::tolower(static_cast<unsigned char>(text[index]))));
    }
    return key;
}

// Shared entries win for Any; a concrete target prefers its own entry and then
// falls back to the shared one. A target-specific entry is never returned for
// a different target. With Any, a mnemonic that only one VM defines is found;
// if two VMs define it differently and there is no shared entry it is
// ambiguous and the caller must pass a target.
const Entry* find_entry(std::string_view mnemonic, InstructionTarget target) {
    const std::string key = normalized(mnemonic);
    if (key.empty()) {
        return nullptr;
    }
    const Entry* shared = nullptr;
    const Entry* wanted = nullptr;
    const Entry* only_specific = nullptr;
    int specific_count = 0;
    for (const Entry& entry : kEntries) {
        if (entry.mnemonic != key) {
            continue;
        }
        if (entry.target == InstructionTarget::Any) {
            shared = &entry;
            continue;
        }
        ++specific_count;
        only_specific = &entry;
        if (target != InstructionTarget::Any && entry.target == target) {
            wanted = &entry;
        }
    }
    if (target != InstructionTarget::Any) {
        return wanted != nullptr ? wanted : shared;
    }
    if (shared != nullptr) {
        return shared;
    }
    return specific_count == 1 ? only_specific : nullptr;
}

InstructionHelp make_help(const Entry& entry) {
    return InstructionHelp{std::string(entry.name), std::string(entry.signature),
                           std::string(entry.description)};
}

}  // namespace

InstructionTarget instruction_target_from_id(std::string_view id) {
    const std::string key = normalized(id);
    if (key == "kr32") {
        return InstructionTarget::Kr32;
    }
    if (key == "kr216") {
        return InstructionTarget::Kr216;
    }
    if (key == "kr232") {
        return InstructionTarget::Kr232;
    }
    return InstructionTarget::Any;
}

std::optional<InstructionHelp> instruction_help(std::string_view mnemonic,
                                                InstructionTarget target) {
    const Entry* entry = find_entry(mnemonic, target);
    if (entry == nullptr) {
        return std::nullopt;
    }
    return make_help(*entry);
}

std::optional<InstructionHelp> instruction_help(std::string_view mnemonic,
                                                std::string_view target_id) {
    return instruction_help(mnemonic, instruction_target_from_id(target_id));
}

bool has_instruction_help(std::string_view mnemonic, InstructionTarget target) {
    return find_entry(mnemonic, target) != nullptr;
}

std::string format_instruction_help(std::string_view actual, std::string_view mnemonic,
                                    InstructionTarget target) {
    const Entry* entry = find_entry(mnemonic, target);
    std::string text;
    if (entry == nullptr) {
        text.assign(actual);
        if (!text.empty()) {
            text.push_back('\n');
        }
        text += "Unknown instruction; no description is available";
        return text;
    }
    if (!actual.empty()) {
        text.assign(actual);
        text.push_back('\n');
    }
    text += entry->signature;
    text.push_back('\n');
    text += entry->description;
    return text;
}

std::string format_instruction_help(std::string_view actual, std::string_view mnemonic,
                                    std::string_view target_id) {
    return format_instruction_help(actual, mnemonic,
                                   instruction_target_from_id(target_id));
}

std::vector<InstructionHelpEntry> instruction_help_entries() {
    std::vector<InstructionHelpEntry> entries;
    entries.reserve(std::size(kEntries));
    for (const Entry& entry : kEntries) {
        entries.push_back(InstructionHelpEntry{entry.mnemonic, entry.target, make_help(entry)});
    }
    return entries;
}

}  // namespace krdbg
