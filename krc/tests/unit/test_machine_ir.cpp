// The machine-IR printer, checked rather than asserted (R1, `docs/optimize.md` §7).
//
// The round-trip is the point: every instruction line the backend really emits must
// parse into the representation and print back to the same text, so that a lowering
// written against the representation cannot be silently lossy. The corpus tests at
// the bottom run over real emitted assembly rather than hand-written lines, because a
// hand-written set only covers the shapes I already thought of.

#include "doctest.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <filesystem>
#include <map>
#include <set>
#include <iostream>
#include <fstream>
#include <sstream>
#include <utility>
#include <vector>

#include "asm/kr32_assembler.h"
#include "asm/kr32_encoder.h"
#include "backend/machine_ir.h"
#include "backend/kr32_backend.h"
#include "krc/frontend/diagnostics.h"
#include "krc/frontend/parser.h"
#include "krc/frontend/preprocessor.h"
#include "krc/frontend/sema.h"
#include "krc/frontend/source_manager.h"
#include "ir/ir.h"
#include "irgen/c_irgen.h"
#include "krc/target/target.h"

using namespace krc::backend::machine;

namespace {

// The C path of the front end, as `test_irgen.cpp` drives it. Duplicated rather than
// shared because it is three lines of wiring and a shared helper would need its own
// header for one caller.
std::unique_ptr<krc::ir::Module> generate(const std::string& source, bool cxx = false) {
    using namespace krc::frontend;
    SourceManager sources;
    DiagnosticEngine diagnostics(sources);
    const auto file = sources.add_buffer(cxx ? "round_trip.cpp" : "round_trip.c", std::string(source));
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    Preprocessor preprocessor(sources, diagnostics, profile);
    auto tokens = preprocessor.preprocess(file);
    Parser parser(std::move(tokens), diagnostics, sources, cxx);
    auto ast = parser.parse_translation_unit();
    if (!ast || parser.had_error() || diagnostics.has_errors()) {
        return nullptr;
    }
    Sema sema(diagnostics, profile, cxx);
    sema.analyze(*ast);
    if (diagnostics.has_errors()) {
        return nullptr;
    }
    krc::irgen::CIRGen irgen(sema, *ast, profile, diagnostics);
    auto module = irgen.generate();
    if (!module) {
        return nullptr;
    }
    krc::ir::Verifier verifier;
    std::string verify_error;
    if (!verifier.verify(*module, verify_error)) {
        return nullptr;
    }
    return module;
}

// Every non-empty line of an emitted assembly file, classified.
std::vector<std::string> instruction_lines(const std::string& assembly) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < assembly.size()) {
        const auto end = assembly.find('\n', start);
        const auto line = assembly.substr(start, end == std::string::npos ? std::string::npos
                                                                         : end - start);
        // An indent means "instruction or directive"; a directive is recognised by
        // its leading dot and is not part of the representation.
        if (line.size() > 8 && line.substr(0, 8) == "        ") {
            const auto first = line.substr(8).find_first_not_of(" \t");
            if (first != std::string::npos && line.substr(8)[first] != '.') {
                lines.push_back(line);
            }
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return lines;
}

}  // namespace

namespace {

bool printed_after_annotations(const krc::backend::machine::Function& function,
                               const std::string& assembly) {
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block.instructions) {
            if (assembly.find(print_instruction(instruction)) == std::string::npos) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace
TEST_CASE("A machine instruction prints in the assembler's syntax") {
    Instruction store;
    store.opcode = Opcode::Store;
    // A store is destination first: the address operand comes before the source.
    store.operands = {Operand::frame_offset(12), Operand::physical(0)};
    CHECK(print_instruction(store) == "        STORE [R7 + 12], R0\n");

    Instruction load;
    load.opcode = Opcode::Load;
    load.operands = {Operand::physical(1), Operand::frame_offset(68)};
    CHECK(print_instruction(load) == "        LOAD R1, [R7 + 68]\n");

    // A negative displacement keeps the sign inside the bracket, which is how the
    // backend prints the outgoing-argument area below the frame base.
    Instruction below;
    below.opcode = Opcode::Load;
    below.operands = {Operand::physical(0), Operand::frame_offset(-4)};
    CHECK(print_instruction(below) == "        LOAD R0, [R7 - 4]\n");
}

TEST_CASE("Immediates, symbols and comments print as the backend prints them") {
    Instruction adjust;
    adjust.opcode = Opcode::AdjustStack;
    adjust.operands = {Operand::immediate(-104)};
    CHECK(print_instruction(adjust) == "        ADJSP #-104\n");

    Instruction add;
    add.opcode = Opcode::Add;
    add.operands = {Operand::physical(0), Operand::physical(0), Operand::immediate(4)};
    CHECK(print_instruction(add) == "        ADD R0, R0, #4\n");

    Instruction call;
    call.opcode = Opcode::Call;
    call.operands = {Operand::named("memcpy")};
    CHECK(print_instruction(call) == "        CALL memcpy\n");

    Instruction commented;
    commented.opcode = Opcode::Halt;
    commented.comment = "unsupported";
    CHECK(print_instruction(commented) == "        HALT ; unsupported\n");
}

TEST_CASE("A function prints its symbol, labels and instructions in order") {
    Function function;
    function.symbol = "sum5";
    Block entry;
    entry.label = ".Lsum5.entry";
    Instruction push;
    push.opcode = Opcode::Push;
    push.operands = {Operand::physical(7)};
    entry.instructions.push_back(push);
    Instruction adjust;
    adjust.opcode = Opcode::AdjustStack;
    adjust.operands = {Operand::immediate(-104)};
    entry.instructions.push_back(adjust);
    function.blocks.push_back(entry);

    CHECK(print_function(function) ==
          "sum5:\n"
          ".Lsum5.entry:\n"
          "        PUSH R7\n"
          "        ADJSP #-104\n");
}

TEST_CASE("A virtual register prints distinctly from a physical one") {
    Instruction move;
    move.opcode = Opcode::Mov;
    move.operands = {Operand::physical(0), Operand::virtual_register(3)};
    CHECK(print_instruction(move) == "        MOV R0, %v3\n");
}

TEST_CASE("Parsing a printed instruction reproduces it") {
    for (const auto* text : {"        STORE [R7 + 12], R0\n",
                             "        STORE8 [R1], R2\n",
                             "        FSTORE.D [R7 + 16], F0\n",
                             "        LOAD R1, [R7 + 68]\n",
                             "        LOAD R0, [R7 - 4]\n",
                             "        ADJSP #-104\n",
                             "        ADJSP #16\n",
                             "        ADD R0, R0, #4\n",
                             "        MOV R0, R1\n",
                             "        MOV R0, #0\n",
                             "        CALL memcpy\n",
                             "        JMP .Lmain.exit\n",
                             "        HALT ; unsupported\n",
                             "        RET\n"}) {
        const auto parsed = parse_instruction(std::string_view(text).substr(0, std::string_view(text).size() - 1));
        REQUIRE(parsed.has_value());
        CHECK(print_instruction(*parsed) == text);
    }
}

TEST_CASE("The machine parser accepts only the destination-first store order") {
    // The text form is a clean break, not an alias: a register-first store is not
    // read back, so no producer can keep emitting the old order and pass unnoticed.
    for (const auto* old_order : {"        STORE R0, [R7 + 12]\n",
                                  "        STORE8 R2, [R1]\n",
                                  "        FSTORE.D F0, [R7 + 16]\n"}) {
        const auto text = std::string_view(old_order);
        CHECK_FALSE(parse_instruction(text.substr(0, text.size() - 1)).has_value());
    }
    // A store whose two operands are both in the new order parses and prints back.
    const auto parsed = parse_instruction("        FSTORE.W [R3 + 8], F1");
    REQUIRE(parsed.has_value());
    CHECK(print_instruction(*parsed) == "        FSTORE.W [R3 + 8], F1\n");
}

TEST_CASE("Destination-first store text encodes to the same word as the encoder") {
    // Text order is the only change: the destination-first spelling drives the same
    // encoder arguments (and therefore the same machine word) the register-first
    // spelling did. `STORE [R2], R3` is opcode 0x02, source R3 in Rd, base R2 in
    // Rs1, register-indirect mode; `MSTORE [R5], T4` puts tile T4 in Rd and base R5
    // in Rs1. Both words are checked against the encoder directly.
    const auto assemble_word = [](const std::string& instruction) {
        krc::asmkr32::AssemblyResult result;
        std::string error;
        INFO(instruction);
        REQUIRE_MESSAGE(krc::asmkr32::assemble("        .text\n" + instruction + "\n",
                                               result, error),
                        error);
        REQUIRE(result.text.size() >= 4);
        // The text section is little-endian, the layout of the machine word.
        return static_cast<std::uint32_t>(result.text[0]) |
               (static_cast<std::uint32_t>(result.text[1]) << 8) |
               (static_cast<std::uint32_t>(result.text[2]) << 16) |
               (static_cast<std::uint32_t>(result.text[3]) << 24);
    };
    const auto encode_word = [](krc::asmkr32::Opcode opcode, std::uint8_t rd,
                                std::uint8_t rs1, std::uint8_t mode, bool literal) {
        std::string error;
        const auto encoded = krc::asmkr32::encode(opcode, rd, rs1, mode, literal, 0, false,
                                                  0, error);
        REQUIRE_MESSAGE(encoded.has_value(), error);
        return encoded->words[0];
    };
    CHECK(assemble_word("STORE [R2], R3") ==
          encode_word(krc::asmkr32::Opcode::Store, 3, 2, 2, true));
    CHECK(assemble_word("STORE8 [R1], R2") ==
          encode_word(krc::asmkr32::Opcode::Store8, 2, 1, 2, true));
    CHECK(assemble_word("STORE16 [R4], R9") ==
          encode_word(krc::asmkr32::Opcode::Store16, 9, 4, 2, true));
    CHECK(assemble_word("MSTORE [R5], T4") ==
          encode_word(krc::asmkr32::Opcode::MStore, 4, 5, 2, false));
    CHECK(assemble_word("VSTORE [R5], T4") ==
          encode_word(krc::asmkr32::Opcode::MStore, 4, 5, 2, true));
}

TEST_CASE("A label or a directive is not an instruction") {
    CHECK_FALSE(parse_instruction(".Lsum5.entry:").has_value());
    CHECK_FALSE(parse_instruction("        .word 48").has_value());
    CHECK_FALSE(parse_instruction("").has_value());
}

TEST_CASE("The unsigned inverse branches print, parse and name their opcode") {
    // The branch selection inverts an unsigned comparison into JCS, JHI or JLS. A
    // mnemonic the representation cannot name is printed as text and left out of the
    // recording, so the three need their own opcode, printer and parser entry.
    for (const auto& [mnemonic, opcode] :
         {std::pair<std::string_view, Opcode>{"JCS", Opcode::JumpIfCarrySet},
          {"JHI", Opcode::JumpIfHigher},
          {"JLS", Opcode::JumpIfLowerOrSame}}) {
        Instruction instruction;
        instruction.opcode = opcode;
        instruction.operands = {Operand::named(".Ltarget")};
        const auto text = print_instruction(instruction);
        CHECK(text == "        " + std::string(mnemonic) + " .Ltarget\n");

        const auto parsed =
            parse_instruction(std::string_view(text).substr(0, text.size() - 1));
        REQUIRE(parsed.has_value());
        CHECK(parsed->opcode == opcode);
        CHECK(print_instruction(*parsed) == text);

        const auto mapped = mnemonic_to_opcode(mnemonic);
        REQUIRE(mapped.has_value());
        CHECK(*mapped == opcode);
    }
    // JCC keeps naming carry-clear (unsigned less-than): the new set does not
    // replace it, it completes it.
    const auto carry = mnemonic_to_opcode("JCC");
    REQUIRE(carry.has_value());
    CHECK(*carry == Opcode::JumpIfCarry);
}

TEST_CASE("The round-trip covers the shapes only a richer program produces") {
    // Floats, byte accesses, a call and a switch: the opcodes the first sample never
    // reaches (`FLOAD.D`, `LOAD8S`, `STORE8`, `CALL`, `RET`, `PUSH`, `POP`, `HALT`).
    const auto source = std::string(R"SRC(
extern int putchar(int);
double scale(double value, double factor) { return value * factor; }
int classify(char *bytes, int count) {
    int total = 0;
    for (int index = 0; index < count; index = index + 1) {
        switch (bytes[index]) {
        case 'a': total = total + 1; break;
        case 'b': total = total + 2; break;
        default: putchar(bytes[index]); break;
        }
    }
    return total;
}
)SRC");
    const auto module = generate(source);
    REQUIRE(module);

    krc::backend::Kr32Backend backend(*module,
                                      krc::target::get_target(krc::target::TargetId::Kr32));
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    const auto lines = instruction_lines(*assembly);
    REQUIRE(lines.size() > 30);
    std::size_t unmatched = 0;
    std::string first_unmatched;
    for (const auto& line : lines) {
        const auto parsed = parse_instruction(line);
        const bool matches = parsed && print_instruction(*parsed) == line + "\n";
        if (!matches) {
            if (unmatched == 0) {
                first_unmatched = line;
            }
            ++unmatched;
        }
    }
    INFO("first unmatched: " << first_unmatched);
    CHECK(unmatched == 0);
}
namespace {

std::string printed_mnemonic(const Instruction& instruction) {
    const auto text = print_instruction(instruction);
    const auto start = text.find_first_not_of(" ");
    const auto end = text.find(" ", start);
    return text.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

}  // namespace

TEST_CASE("The prologue conversion records the same instructions it prints") {
    // The first converted emit site. The recording exists so the text and the machine
    // form cannot disagree: one call site produces both, and this holds the first one
    // to that.
    krc::ir::Module module{krc::target::TargetId::Kr32};
    const auto i32 = module.types().int_type(32);
    const auto type = module.types().function_type(i32, std::vector<krc::ir::TypePtr>{i32});
    auto* function = module.add_function("answer", type, krc::ir::Linkage::External);
    auto* argument = function->add_parameter(i32, "argument");
    auto* entry = function->add_block("entry");

    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    builder.create_ret(argument);

    krc::backend::Kr32Backend backend(module,
                                      krc::target::get_target(krc::target::TargetId::Kr32));
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    const auto* recorded = backend.machine_function("answer");
    REQUIRE(recorded != nullptr);
    REQUIRE_FALSE(recorded->blocks.empty());
    const auto& instructions = recorded->blocks.front().instructions;
    REQUIRE(instructions.size() >= 3);

    CHECK(printed_mnemonic(instructions[0]) == "PUSH");
    CHECK(printed_mnemonic(instructions[1]) == "ADJSP");
    CHECK(printed_mnemonic(instructions[2]) == "LEA");

    // The recorded sequence is a prefix of the instruction sequence that was
    // emitted. Compared as sequences, not as a substring: labels and comments sit
    // between instructions in the text, and the recording deliberately does not
    // carry them.
    // Every recorded instruction appears in the emitted text, in the same order. A
    // subsequence rather than a prefix: sites converted later (the parameter stores,
    // the epilogue) still emit raw text, so the recording skips them.
    const auto emitted = instruction_lines(*assembly);
    std::size_t position = 0;
    std::size_t missing = 0;
    for (const auto& instruction : instructions) {
        const auto wanted = print_instruction(instruction);
        while (position < emitted.size() && emitted[position] + "\n" != wanted) {
            ++position;
        }
        if (position == emitted.size()) {
            ++missing;
        } else {
            ++position;
        }
    }
    CHECK(missing == 0);

    // How much of the function the recording covers. This number is the remaining
    // work in the conversion, so it is asserted rather than admired: a site that was
    // converted raises it, and one that regresses lowers it.
    const auto recorded_count = instructions.size();
    const auto emitted_count = emitted.size();
    INFO("recorded " << recorded_count << " of " << emitted_count << " instructions");
    CHECK(recorded_count * 10 >= emitted_count * 8);
}
TEST_CASE("The recording covers most of a realistic function") {
    // The conversion's progress meter. A simple function records completely; the
    // interesting number is what a realistic one records, because that is how much of
    // the emitter a machine-level allocation would actually be able to see.
    const auto source = std::string(R"SRC(
extern int putchar(int);
int accumulate(int *values, int count) {
    int total = 0;
    for (int index = 0; index < count; index = index + 1) {
        total = total + values[index];
    }
    return total;
}
int describe(int value, int other) {
    if (value < other) {
        return value - other;
    } else if (value == other) {
        putchar(value);
        return 0;
    }
    return value + other;
}
)SRC");
    const auto module = generate(source);
    REQUIRE(module);

    krc::backend::Kr32Backend backend(*module,
                                      krc::target::get_target(krc::target::TargetId::Kr32));
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    std::size_t recorded = 0;
    for (const auto& function : module->functions()) {
        if (!function || function->declaration) {
            continue;
        }
        const auto* machine_function = backend.machine_function(function->name);
        if (machine_function == nullptr) {
            continue;
        }
        std::size_t function_recorded = 0;
        for (const auto& block : machine_function->blocks) {
            function_recorded += block.instructions.size();
        }
        recorded += function_recorded;
        // Temporary diagnostic: which mnemonics of this function are unrecorded.
        const auto marker = "\n" + function->name + ":\n";
        const auto start = assembly->find(marker);
        if (start != std::string::npos) {
            auto end = assembly->find("\n        .text\n", start);
            if (end == std::string::npos) {
                end = assembly->size();
            }
            const auto span = assembly->substr(start, end - start);
            const auto lines = instruction_lines(span);
            std::size_t position = 0;
            std::string missing;
            for (const auto& line : lines) {
                bool found = false;
                for (const auto& block : machine_function->blocks) {
                    for (const auto& instruction : block.instructions) {
                        if (print_instruction(instruction) == line + "\n") {
                            found = true;
                            break;
                        }
                    }
                    if (found) {
                        break;
                    }
                }
                if (!found) {
                    missing += " " + line.substr(8, line.find(' ', 8) - 8);
                }
            }
            // Printed only when something is missing: the diagnostic is the list of
            // sites still emitting raw text, which is the remaining conversion work.
            if (!missing.empty()) {
                std::cerr << "[" << function->name << "] recorded " << function_recorded
                          << " of " << lines.size() << "; unrecorded:" << missing << "\n";
            }
            static_cast<void>(position);
        }
    }
    const auto emitted = instruction_lines(*assembly).size();
    INFO("recorded " << recorded << " of " << emitted << " instructions");
    REQUIRE(emitted > 40);
    // Complete for this program: every instruction of both functions is recorded, so
    // the machine form is the output rather than a description of it. A regression
    // here means a converted site was reverted.
    CHECK(recorded == emitted);
}
TEST_CASE("The recording carries the one branch the layout selects") {
    // The layout-aware conditional branch is one instruction, not a conditional plus
    // an unconditional jump, and the recording is the emitter's own output: the
    // recorded form must show the selected branch and not the jump it replaced.
    const auto module = generate(std::string(R"SRC(
int classify(int value) {
    if (value < 5) return 1;
    return 2;
}
)SRC"));
    REQUIRE(module);

    krc::backend::Kr32Backend backend(
        *module, krc::target::get_target(krc::target::TargetId::Kr32),
        krc::backend::OptimizationLevel::O2);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    const auto* recorded = backend.machine_function("classify");
    REQUIRE(recorded != nullptr);
    std::size_t conditional = 0;
    bool branches_to_the_false_arm = false;
    bool jumps_to_the_false_arm = false;
    for (const auto& block : recorded->blocks) {
        for (const auto& instruction : block.instructions) {
            const auto text = print_instruction(instruction);
            const auto space = text.find(' ', 8);
            if (space == std::string::npos) {
                continue;
            }
            const auto mnemonic = text.substr(8, space - 8);
            if (mnemonic == "JMP") {
                if (text.find(".Lclassify.if.else") != std::string::npos) {
                    jumps_to_the_false_arm = true;
                }
            } else if (!mnemonic.empty() && mnemonic.front() == 'J') {
                ++conditional;
                if (text.find(".Lclassify.if.else") != std::string::npos) {
                    branches_to_the_false_arm = true;
                }
            }
        }
    }
    // One conditional branch, inverted to name the block after the then-block; the
    // unconditional jump the pair used to carry to that same block is gone.
    CHECK(conditional == 1);
    CHECK(branches_to_the_false_arm);
    CHECK_FALSE(jumps_to_the_false_arm);
}
TEST_CASE("The recording carries the threaded short-circuit branch") {
    // The `&&` lowering stages its first comparison's 0/1 result through an i1 slot
    // and reloads it at a join. The join is threaded into the predecessors, so the
    // recording must show the comparison's branch at the predecessor and nothing of
    // the materialisation: no compare diamond labels, no 0/1 move pair and no store
    // or reload of the boolean slot.
    const auto module = generate(std::string(R"SRC(
int choose(int a, int b) {
    if (a > 0 && b > 0) { return 1; }
    return 2;
}
)SRC"));
    REQUIRE(module);

    krc::backend::Kr32Backend backend(
        *module, krc::target::get_target(krc::target::TargetId::Kr32),
        krc::backend::OptimizationLevel::O0);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    // The materialisation is gone from the text the recording is compared against.
    CHECK(assembly->find(".icmp.") == std::string::npos);
    CHECK(assembly->find("MOV R2, #0\n") == std::string::npos);
    CHECK(assembly->find("MOV R2, #1\n") == std::string::npos);
    CHECK(assembly->find(".Lchoose.logic.end:") == std::string::npos);

    const auto* recorded = backend.machine_function("choose");
    REQUIRE(recorded != nullptr);
    std::size_t conditional = 0;
    bool all_branches_in_text = true;
    for (const auto& block : recorded->blocks) {
        for (const auto& instruction : block.instructions) {
            const auto text = print_instruction(instruction);
            const auto space = text.find(' ', 8);
            if (space == std::string::npos) {
                continue;
            }
            const auto mnemonic = text.substr(8, space - 8);
            if (mnemonic.empty() || mnemonic.front() != 'J' || mnemonic == "JMP") {
                continue;
            }
            ++conditional;
            if (assembly->find(text) == std::string::npos) {
                all_branches_in_text = false;
            }
        }
    }
    // Two comparisons, two branches, and each recorded branch is the emitted text.
    CHECK(conditional == 2);
    CHECK(all_branches_in_text);
}
TEST_CASE("The recording carries the collapsed short-circuit chain") {
    // Three `||` operands make two links: the first join also seeds the next slot
    // and branches to the next join. Collapsing the chain threads the seeded constant
    // through, so the recording must show a branch per comparison and nothing of the
    // joins, slots or 0/1 moves the materialised path would emit.
    const auto module = generate(std::string(R"SRC(
int either(int a, int b, int c) {
    if (a > 0 || b > 0 || c > 0) { return 1; }
    return 2;
}
)SRC"));
    REQUIRE(module);

    krc::backend::Kr32Backend backend(
        *module, krc::target::get_target(krc::target::TargetId::Kr32),
        krc::backend::OptimizationLevel::O0);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    CHECK(assembly->find(".icmp.") == std::string::npos);
    CHECK(assembly->find(".Leither.logic.end:") == std::string::npos);
    CHECK(assembly->find("STORE8") == std::string::npos);

    const auto* recorded = backend.machine_function("either");
    REQUIRE(recorded != nullptr);
    std::size_t conditional = 0;
    bool all_in_text = true;
    bool jumps_to_a_join = false;
    std::string first_missing;
    for (const auto& block : recorded->blocks) {
        for (const auto& instruction : block.instructions) {
            const auto text = print_instruction(instruction);
            const auto space = text.find(' ', 8);
            if (space == std::string::npos) {
                continue;
            }
            const auto mnemonic = text.substr(8, space - 8);
            if (mnemonic.empty() || mnemonic.front() != 'J') {
                continue;
            }
            if (mnemonic != "JMP") {
                ++conditional;
            } else if (text.find(".Leither.logic.end") != std::string::npos) {
                jumps_to_a_join = true;
            }
            if (assembly->find(text) == std::string::npos) {
                if (first_missing.empty()) {
                    first_missing = text;
                }
                all_in_text = false;
            }
        }
    }
    INFO("first missing: " << first_missing);
    // One branch per comparison, no jump into a join, and every recorded branch is
    // the emitted text.
    CHECK(conditional == 3);
    CHECK_FALSE(jumps_to_a_join);
    CHECK(all_in_text);
}
TEST_CASE("The recording carries the single-branch comparison materialisation") {
    // A returned comparison still materialises its 0/1 result, but the predicate's
    // own branch jumps over the 0 and the 1 is written first: one branch where the
    // two-branch diamond was a `Jcond` plus a `JMP` to a true label.
    const auto module = generate(std::string(R"SRC(
int below(int value) { return value < 1023; }
)SRC"));
    REQUIRE(module);

    krc::backend::Kr32Backend backend(
        *module, krc::target::get_target(krc::target::TargetId::Kr32),
        krc::backend::OptimizationLevel::O2);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    CHECK(assembly->find("JLT .Lbelow.icmp.0.done") != std::string::npos);
    CHECK(assembly->find("JMP .Lbelow.icmp.") == std::string::npos);
    CHECK(assembly->find(".Lbelow.icmp.0.true:") == std::string::npos);

    const auto* recorded = backend.machine_function("below");
    REQUIRE(recorded != nullptr);
    bool predicate_branch_recorded = false;
    bool jump_to_a_materialisation = false;
    for (const auto& block : recorded->blocks) {
        for (const auto& instruction : block.instructions) {
            const auto text = print_instruction(instruction);
            if (text == "        JLT .Lbelow.icmp.0.done\n") {
                predicate_branch_recorded = true;
            }
            if (text.find("        JMP .Lbelow.icmp.") == 0) {
                jump_to_a_materialisation = true;
            }
        }
    }
    CHECK(predicate_branch_recorded);
    CHECK_FALSE(jump_to_a_materialisation);
}
TEST_CASE("The recording carries the branch the reordered layout makes fall through") {
    // In IR order a join block separates the branch from both arms. The layout pass
    // prints an arm next, so the recording must show one conditional branch and no
    // unconditional jump between the arms it used to need.
    krc::ir::Module module(krc::target::TargetId::Kr32);
    const auto i32 = module.types().int_type(32);
    const auto type = module.types().function_type(
        i32, std::vector<krc::ir::TypePtr>{i32});
    auto* function = module.add_function("bisect", type, krc::ir::Linkage::External);
    auto* argument = function->add_parameter(i32, "value");
    auto* entry = function->add_block("entry");
    auto* join = function->add_block("join");
    auto* take_left = function->add_block("take.left");
    auto* take_right = function->add_block("take.right");
    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, argument,
                                          module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, take_left, take_right);
    builder.set_insert_point(take_left);
    builder.create_br(join);
    builder.set_insert_point(take_right);
    builder.create_br(join);
    builder.set_insert_point(join);
    builder.create_ret(module.constant_int(i32, 0));
    krc::backend::Kr32Backend backend(
        module, krc::target::get_target(krc::target::TargetId::Kr32),
        krc::backend::OptimizationLevel::O0);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    CHECK(assembly->find("JMP .Lbisect.take.left") == std::string::npos);
    CHECK(assembly->find("JMP .Lbisect.take.right") == std::string::npos);

    const auto* recorded = backend.machine_function("bisect");
    REQUIRE(recorded != nullptr);
    std::size_t conditional = 0;
    bool jumps_between_arms = false;
    for (const auto& block : recorded->blocks) {
        for (const auto& instruction : block.instructions) {
            const auto text = print_instruction(instruction);
            const auto space = text.find(' ', 8);
            if (space == std::string::npos) {
                continue;
            }
            const auto mnemonic = text.substr(8, space - 8);
            if (mnemonic.empty() || mnemonic.front() != 'J') {
                continue;
            }
            if (mnemonic == "JMP") {
                if (text.find("        JMP .Lbisect.take.") == 0) {
                    jumps_between_arms = true;
                }
                continue;
            }
            ++conditional;
        }
    }
    CHECK(conditional == 1);
    CHECK_FALSE(jumps_between_arms);
}
TEST_CASE("The frame-address fold sums the constant into the LEA displacement") {
    // The shape the GEP lowering cannot see: a frame address LEA and a constant
    // advance that a later IR instruction emits. `.Ldbg.` line labels carry no
    // control flow, so the window looks through them and the ADD disappears.
    const auto input = std::string(
        "f:\n"
        "        PUSH R7\n"
        "        LEA R14, [R7 + 24]\n"
        ".Ldbg.f.1:\n"
        "        ADD R14, R14, #16\n"
        ".Ldbg.f.2:\n"
        "        POP R7\n"
        "        RET\n");
    const auto folded = krc::backend::fold_lea_add(input);
    CHECK(folded.find("        LEA R14, [R7 + 40]\n") != std::string::npos);
    CHECK(folded.find("ADD R14") == std::string::npos);
    CHECK(folded.find(".Ldbg.f.1:") != std::string::npos);
    CHECK(folded.find(".Ldbg.f.2:") != std::string::npos);
}

TEST_CASE("The frame-address fold sums at the address width") {
    // The boundary the 11-bit inline field decides: 1020 + 4 and 1023 + 1 both
    // reach 1024, which the assembler encodes with its extension word; a negative
    // base and a negative immediate keep their signs.
    const auto input = std::string(
        "        LEA R5, [R7 + 1020]\n"
        "        ADD R5, R5, #4\n"
        "        LEA R6, [R7 + 1023]\n"
        "        ADD R6, R6, #1\n"
        "        LEA R3, [R7 - 8]\n"
        "        ADD R3, R3, #4\n"
        "        LEA R1, [R7 + 8]\n"
        "        ADD R1, R1, #-8\n");
    const auto folded = krc::backend::fold_lea_add(input);
    CHECK(folded.find("LEA R5, [R7 + 1024]") != std::string::npos);
    CHECK(folded.find("LEA R6, [R7 + 1024]") != std::string::npos);
    CHECK(folded.find("LEA R3, [R7 - 4]") != std::string::npos);
    CHECK(folded.find("LEA R1, [R7 + 0]") != std::string::npos);
}

TEST_CASE("The frame-address fold refuses pairs it cannot prove") {
    const auto unchanged = [](const std::string& input) {
        CHECK(krc::backend::fold_lea_add(input) == input);
    };
    // Different registers: the ADD is not this LEA's address advance.
    unchanged("        LEA R1, [R7 + 8]\n        ADD R2, R1, #4\n");
    // A control-flow label between them: a branch could enter at the ADD.
    unchanged("        LEA R1, [R7 + 8]\n.Lf.block:\n        ADD R1, R1, #4\n");
    // Any other instruction between them.
    unchanged(
        "        LEA R1, [R7 + 8]\n        MOV R2, #0\n        ADD R1, R1, #4\n");
    // Not a frame address: a symbol address and the frame base itself.
    unchanged("        LEA R1, [.str]\n        ADD R1, R1, #4\n");
    unchanged("        LEA R1, [SP]\n        ADD R1, R1, #4\n");
    // The ADD has to write the register the LEA loaded.
    unchanged("        LEA R1, [R7 + 8]\n        ADD R1, R2, #4\n");
}

TEST_CASE("The recording carries the null comparison as an inline zero") {
    const auto module = generate(std::string(R"SRC(
int missing(int *pointer) { if (pointer == 0) return 1; return 2; }
int missing_value(int *pointer) { return pointer == 0; }
)SRC"));
    REQUIRE(module);

    krc::backend::Kr32Backend backend(*module,
                                      krc::target::get_target(krc::target::TargetId::Kr32));
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    for (const auto* name : {"missing", "missing_value"}) {
        const auto* recorded = backend.machine_function(name);
        REQUIRE(recorded != nullptr);
        bool compared_with_zero = false;
        for (const auto& block : recorded->blocks) {
            for (const auto& instruction : block.instructions) {
                if (instruction.opcode != Opcode::Cmp || instruction.operands.size() != 2) {
                    continue;
                }
                const auto& right = instruction.operands[1];
                if (right.kind != Operand::Kind::Immediate || right.value != 0) {
                    continue;
                }
                compared_with_zero = true;
                CHECK(assembly->find(print_instruction(instruction)) != std::string::npos);
            }
        }
        INFO("function " << name);
        CHECK(compared_with_zero);
    }
    CHECK(assembly->find("MOV R1, #0") == std::string::npos);
}

TEST_CASE("The recording carries the folded frame address") {
    // The folded address is one recorded LEA with the summed displacement, not a
    // LEA followed by an ADD; the displacement past the 11-bit inline field is
    // still a frame offset the recording and the printed text agree on.
    const auto module = generate(std::string(R"SRC(
int inline_displacement(void) {
    int values[2] = {1, 2};
    return values[1];
}
int extension_displacement(void) {
    int padding[300];
    int tail[2] = {0, 1};
    padding[0] = 0;
    return tail[1];
}
)SRC"));
    REQUIRE(module);

    krc::backend::Kr32Backend backend(*module,
                                      krc::target::get_target(krc::target::TargetId::Kr32));
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    const auto recorded_frame_offsets = [&](const std::string& name) {
        std::vector<std::int64_t> offsets;
        const auto* recorded = backend.machine_function(name);
        REQUIRE(recorded != nullptr);
        for (const auto& block : recorded->blocks) {
            for (const auto& instruction : block.instructions) {
                if (instruction.opcode != Opcode::Lea || instruction.operands.size() != 2) {
                    continue;
                }
                if (instruction.operands[1].kind != Operand::Kind::FrameOffset) {
                    continue;
                }
                offsets.push_back(instruction.operands[1].value);
                const auto text = print_instruction(instruction);
                CHECK(assembly->find(text) != std::string::npos);
                const auto parsed = parse_instruction(text.substr(0, text.size() - 1));
                REQUIRE(parsed.has_value());
                CHECK(print_instruction(*parsed) == text);
            }
        }
        return offsets;
    };
    const auto inline_offsets = recorded_frame_offsets("inline_displacement");
    const auto extension_offsets = recorded_frame_offsets("extension_displacement");
    // The folded displacement (frame base 8 plus the element offset 4) names the
    // field directly; an unfolded pair would have recorded only the base.
    CHECK(std::find(inline_offsets.begin(), inline_offsets.end(), 12) !=
          inline_offsets.end());
    // Past the inline field: the tail object's 1212-byte offset plus 4.
    CHECK(std::find(extension_offsets.begin(), extension_offsets.end(), 1216) !=
          extension_offsets.end());
}

TEST_CASE("The recording keeps a runtime index add out of the LEA") {
    const auto module = generate(std::string(R"SRC(
int pick(int index) {
    int values[4];
    values[0] = 7;
    return values[index];
}
)SRC"));
    REQUIRE(module);

    krc::backend::Kr32Backend backend(*module,
                                      krc::target::get_target(krc::target::TargetId::Kr32));
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    const auto* recorded = backend.machine_function("pick");
    REQUIRE(recorded != nullptr);
    std::size_t register_adds = 0;
    bool base_loaded_before = false;
    for (const auto& block : recorded->blocks) {
        for (const auto& instruction : block.instructions) {
            if (instruction.opcode == Opcode::Load && !instruction.operands.empty() &&
                instruction.operands[0].kind == Operand::Kind::PhysicalRegister &&
                instruction.operands[0].value == 0) {
                base_loaded_before = true;
            }
            if (instruction.opcode == Opcode::Add && instruction.operands.size() == 3 &&
                instruction.operands[2].kind == Operand::Kind::PhysicalRegister) {
                ++register_adds;
                CHECK(base_loaded_before);
                CHECK(assembly->find(print_instruction(instruction)) != std::string::npos);
                base_loaded_before = false;
            }
        }
    }
    // The index scales in a register: one register add, and the frame base it
    // adds to is loaded before the add uses it.
    CHECK(register_adds == 1);
}

TEST_CASE("The recording carries the unsigned inverse branch") {
    // An unsigned comparison whose true arm is printed next is inverted into the
    // carry-set branch. The emitted instruction must be one the machine form names,
    // so the recording holds it and its printed form is the emitted text.
    const auto module = generate(std::string(R"SRC(
int classify(unsigned value) {
    if (value < 5) return 1;
    return 2;
}
)SRC"));
    REQUIRE(module);

    krc::backend::Kr32Backend backend(
        *module, krc::target::get_target(krc::target::TargetId::Kr32),
        krc::backend::OptimizationLevel::O0);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());
    CHECK(assembly->find("JCS .Lclassify.if.else") != std::string::npos);

    const auto* recorded = backend.machine_function("classify");
    REQUIRE(recorded != nullptr);
    bool recorded_carry_set = false;
    for (const auto& block : recorded->blocks) {
        for (const auto& instruction : block.instructions) {
            if (instruction.opcode == Opcode::JumpIfCarrySet) {
                recorded_carry_set = true;
                CHECK(assembly->find(print_instruction(instruction)) != std::string::npos);
            }
        }
    }
    CHECK(recorded_carry_set);
}
TEST_CASE("The recording carries the data flow allocation needs") {
    // ADR 0051's first step: the printed operands are still physical registers, so the
    // recorded text equals the emitted text; beside them the recording now names the
    // value each instruction defines and reads. Nothing consumes it yet.
    const auto source = std::string(R"SRC(
int arithmetic(int left, int right) {
    int sum = left + right;
    int product = sum * right;
    return product - sum;
}
)SRC");
    const auto module = generate(source);
    REQUIRE(module);

    krc::backend::Kr32Backend backend(*module,
                                      krc::target::get_target(krc::target::TargetId::Kr32));
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    const auto* recorded = backend.machine_function("arithmetic");
    REQUIRE(recorded != nullptr);

    std::size_t definitions = 0;
    std::size_t uses = 0;
    std::set<int> defined;
    for (const auto& block : recorded->blocks) {
        for (const auto& instruction : block.instructions) {
            if (instruction.virtual_destination >= 0) {
                ++definitions;
                defined.insert(instruction.virtual_destination);
            }
            uses += instruction.virtual_sources.size();
        }
    }
    CHECK(definitions >= 2);
    CHECK(uses >= 2);

    // A value defined in the function is also read through the same virtual register,
    // which is what makes the annotation data flow rather than decoration.
    std::set<int> used;
    for (const auto& block : recorded->blocks) {
        for (const auto& instruction : block.instructions) {
            for (const auto source_value : instruction.virtual_sources) {
                used.insert(source_value);
            }
        }
    }
    std::size_t both = 0;
    for (const auto number : defined) {
        if (used.count(number) != 0) {
            ++both;
        }
    }
    INFO("defined " << defined.size() << ", used " << used.size() << ", both " << both);
    CHECK(both >= 1);

    // And the text is still exactly what the emitter printed.
    CHECK(printed_after_annotations(*recorded, *assembly));
}
TEST_CASE("The recording covers the corpus, and says where it does not") {
    // The corpus-wide version of the coverage measurement. Every function is emitted,
    // its recorded instruction count compared with its emitted one, and the unrecorded
    // mnemonics are named: that list is the remaining conversion work, and it is the
    // instrument that worked on the sample.
    namespace fs = std::filesystem;
    const auto corpus = fs::path(KRC_SOURCE_DIR) / "tests" / "corpus" / "extracted";
    std::vector<fs::path> files;
    for (const auto* directory : {"tier1", "tier2"}) {
        for (const auto& entry : fs::directory_iterator(corpus / directory)) {
            const auto extension = entry.path().extension().string();
            if (extension == ".c" || extension == ".cpp") {
                files.push_back(entry.path());
            }
        }
    }
    REQUIRE(files.size() >= 20);

    std::size_t recorded_total = 0;
    std::size_t emitted_total = 0;
    std::map<std::string, std::size_t> unrecorded;
    for (const auto& path : files) {
        std::ifstream input(path);
        REQUIRE(input.good());
        std::stringstream buffer;
        buffer << input.rdbuf();
        const auto module = generate(buffer.str(), path.extension() == ".cpp");
        if (!module) {
            continue;
        }
        krc::backend::Kr32Backend backend(*module,
                                          krc::target::get_target(krc::target::TargetId::Kr32));
        std::string error;
        const auto assembly = backend.emit(error);
        REQUIRE(assembly.has_value());
        const auto lines = instruction_lines(*assembly);
        emitted_total += lines.size();
        for (const auto& function : module->functions()) {
            if (!function || function->declaration) {
                continue;
            }
            const auto* recorded = backend.machine_function(function->name);
            if (recorded == nullptr) {
                continue;
            }
            for (const auto& block : recorded->blocks) {
                recorded_total += block.instructions.size();
            }
            // Which of this function's lines the recording does not contain.
            std::set<std::string> have;
            for (const auto& block : recorded->blocks) {
                for (const auto& instruction : block.instructions) {
                    have.insert(print_instruction(instruction));
                }
            }
            const auto marker = "\n" + function->name + ":\n";
            const auto start = assembly->find(marker);
            if (start == std::string::npos) {
                continue;
            }
            auto end = assembly->find("\n        .text\n", start);
            if (end == std::string::npos) {
                end = assembly->size();
            }
            for (const auto& line : instruction_lines(assembly->substr(start, end - start))) {
                if (have.count(line + "\n") == 0) {
                    const auto space = line.find(' ', 8);
                    ++unrecorded[line.substr(8, space - 8)];
                }
            }
        }
    }
    std::string summary;
    for (const auto& [name, count] : unrecorded) {
        summary += " " + name + "=" + std::to_string(count);
    }
    std::cerr << "[corpus] recorded " << recorded_total << " of " << emitted_total
              << "; unrecorded:" << summary << "\n";
    REQUIRE(emitted_total > 5000);
    // A floor, raised as the conversion completes: the number in implementation.md is
    // the authority, this only stops a regression.
    CHECK(recorded_total * 4 >= emitted_total * 3);
}
TEST_CASE("Every instruction the compiler emits for the whole corpus round-trips") {
    // The corpus-wide claim, not a sample: if any file emits an instruction the
    // representation cannot express, this fails and names the line.
    namespace fs = std::filesystem;
    const auto corpus = fs::path(KRC_SOURCE_DIR) / "tests" / "corpus" / "extracted";
    std::vector<fs::path> files;
    for (const auto* directory : {"tier1", "tier2"}) {
        for (const auto& entry : fs::directory_iterator(corpus / directory)) {
            const auto extension = entry.path().extension().string();
            if (extension == ".c" || extension == ".cpp") {
                files.push_back(entry.path());
            }
        }
    }
    REQUIRE(files.size() >= 20);

    std::size_t checked_lines = 0;
    std::string first_unmatched;
    std::size_t unmatched = 0;
    for (const auto& path : files) {
        std::ifstream input(path);
        REQUIRE(input.good());
        std::stringstream buffer;
        buffer << input.rdbuf();
        const auto module = generate(buffer.str(), path.extension() == ".cpp");
        if (!module) {
            continue;  // a corpus file the front end rejects is another test's business
        }
        // Both levels: `-O1` emits different code (a register instead of a slot, so a
        // `MOV` where `-O0` had a `LOAD`/`STORE`), and a shape it alone produces would
        // otherwise escape the check.
        for (const auto level : {krc::backend::OptimizationLevel::O0,
                                 krc::backend::OptimizationLevel::O1}) {
            krc::backend::Kr32Backend backend(
                *module, krc::target::get_target(krc::target::TargetId::Kr32), level);
            std::string error;
            const auto assembly = backend.emit(error);
            REQUIRE(assembly.has_value());
            for (const auto& line : instruction_lines(*assembly)) {
                ++checked_lines;
                const auto parsed = parse_instruction(line);
                if (!parsed || print_instruction(*parsed) != line + "\n") {
                    if (unmatched == 0) {
                        first_unmatched = path.filename().string() + ": " + line;
                    }
                    ++unmatched;
                }
            }
        }
    }
    INFO("first unmatched: " << first_unmatched);
    // A floor on the corpus actually being processed, not a byte budget: layout-aware
    // conditional branches and KR32's parameter-home and cross-block allocation
    // remove instructions, so this floor tracks the corpus being read, not a size.
    CHECK(checked_lines > 8500);
    CHECK(unmatched == 0);
}
TEST_CASE("Every instruction the backend emits for the runtime round-trips") {
    // Real output, not a hand-written set: this is what proves the representation can
    // express the whole of what the emitter produces today.
    const auto source = std::string(R"SRC(
int accumulate(int *values, int count) {
    int total = 0;
    int index = 0;
    while (index < count) {
        total = total + values[index];
        index = index + 1;
    }
    return total;
}
int describe(int value, int other) {
    if (value < other) {
        return value - other;
    } else if (value == other) {
        return 0;
    }
    return value + other;
}
)SRC");
    const auto module = generate(source);
    REQUIRE(module);

    krc::backend::Kr32Backend backend(*module,
                                      krc::target::get_target(krc::target::TargetId::Kr32));
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE(assembly.has_value());

    const auto lines = instruction_lines(*assembly);
    REQUIRE(lines.size() > 20);
    std::size_t unmatched = 0;
    std::string first_unmatched;
    for (const auto& line : lines) {
        const auto parsed = parse_instruction(line);
        if (!parsed) {
            if (unmatched == 0) {
                first_unmatched = line;
            }
            ++unmatched;
            continue;
        }
        if (print_instruction(*parsed) != line + "\n") {
            if (unmatched == 0) {
                first_unmatched = line;
            }
            ++unmatched;
        }
    }
    INFO("first unmatched: " << first_unmatched);
    CHECK(unmatched == 0);
}
