#include "doctest.h"

#include <string>

#include "backend/kr232_cfg.h"

using krc::backend::eliminate_dead_frame_stores;
using krc::backend::eliminate_local_dead_frame_stores;
using krc::backend::eliminate_dead_register_definitions;
using krc::backend::fold_frame_addresses_to_lea;
using krc::backend::forward_frame_loads_across_blocks;
using krc::backend::reuse_frame_addresses_across_blocks;

TEST_CASE("KR232 keeps the target and arguments of an indirect jump") {
    const std::string input =
        ".Lf:\n"
        "  ld r2, [r13-28]\n"
        "  mov r7, r6\n"
        "  jmp r7\n";
    const auto output = eliminate_dead_register_definitions(input);
    CHECK(output.find("ld r2, [r13-28]") != std::string::npos);
    CHECK(output.find("mov r7, r6") != std::string::npos);
}

TEST_CASE("KR232 removes dead moves across a branch") {
    const std::string input =
        ".Lf:\n"
        "  mov r6, #1\n"
        "  mov r7, #2\n"
        "  jmp .Lend\n"
        ".Lend:\n"
        "  ret\n";
    const auto output = eliminate_dead_register_definitions(input);
    CHECK(output.find("mov r6") == std::string::npos);
    CHECK(output.find("mov r7") == std::string::npos);
    CHECK(output.find(".Lend:") != std::string::npos);
    CHECK(output.find("ret") != std::string::npos);
}

TEST_CASE("KR232 keeps a value stored in the frame") {
    const std::string input =
        ".Lf:\n"
        "  mov r6, #1\n"
        "  st [r13-4], r6\n"
        "  ret\n";
    const auto output = eliminate_dead_register_definitions(input);
    CHECK(output.find("mov r6, #1") != std::string::npos);
}

TEST_CASE("KR232 removes an unused frame load but not an arbitrary load") {
    const std::string input =
        ".Lf:\n"
        "  ld r6, [r13-4]\n"
        "  ld r7, [r7]\n"
        "  ret\n";
    const auto output = eliminate_dead_register_definitions(input);
    CHECK(output.find("ld r6, [r13-4]") == std::string::npos);
    CHECK(output.find("ld r7, [r7]") != std::string::npos);
}

TEST_CASE("KR232 keeps an argument move across a call") {
    const std::string input =
        ".Lf:\n"
        "  mov r2, #1\n"
        "  call target\n"
        "  ret\n";
    const auto output = eliminate_dead_register_definitions(input);
    CHECK(output.find("mov r2, #1") != std::string::npos);
}

TEST_CASE("KR232 dead-store scan sees past a pointer store") {
    const std::string input =
        ".Lf:\n"
        "  st [r13-4], r6\n"
        "  st [r7], r7\n"
        "  st [r13-4], r2\n"
        "  ld r6, [r13-4]\n"
        "  ret\n";
    const auto output = eliminate_local_dead_frame_stores(input);
    CHECK(output.find("st [r13-4], r6") == std::string::npos);
    CHECK(output.find("st [r7], r7") != std::string::npos);
    CHECK(output.find("st [r13-4], r2") != std::string::npos);
}

TEST_CASE("KR232 removes a store overwritten before any read") {
    const std::string input =
        ".Lf:\n"
        "  st [r13-4], r6\n"
        "  jmp .Lend\n"
        ".Lend:\n"
        "  st [r13-4], r7\n"
        "  ld r6, [r13-4]\n"
        "  ret\n";
    const auto output = eliminate_dead_frame_stores(input);
    CHECK(output.find("st [r13-4], r6") == std::string::npos);
    CHECK(output.find("st [r13-4], r7") != std::string::npos);
}

TEST_CASE("KR232 keeps a frame store that is read") {
    const std::string input =
        ".Lf:\n"
        "  st [r13-4], r6\n"
        "  ld r7, [r13-4]\n"
        "  ret\n";
    const auto output = eliminate_dead_frame_stores(input);
    CHECK(output.find("st [r13-4], r6") != std::string::npos);
}

TEST_CASE("KR232 keeps a frame store across a pointer read or call") {
    const std::string pointer_read =
        ".Lf:\n"
        "  st [r13-4], r6\n"
        "  ld r7, [r7]\n"
        "  ret\n";
    const auto through_call =
        ".Lf:\n"
        "  st [r13-4], r6\n"
        "  call target\n"
        "  ret\n";
    CHECK(eliminate_dead_frame_stores(pointer_read).find("st [r13-4], r6") !=
          std::string::npos);
    CHECK(eliminate_dead_frame_stores(through_call).find("st [r13-4], r6") !=
          std::string::npos);
}

TEST_CASE("KR232 forwards a frame load across a block boundary") {
    const std::string input =
        ".Lf:\n"
        "  ld r6, [r13-4]\n"
        "  jmp .Luse\n"
        ".Luse:\n"
        "  ld r6, [r13-4]\n"
        "  ret\n";
    const auto output = forward_frame_loads_across_blocks(input);
    CHECK(output.find("ld r6, [r13-4]") != std::string::npos);
    CHECK(output.find("ld r6, [r13-4]") == output.rfind("ld r6, [r13-4]"));
}

TEST_CASE("KR232 keeps a frame load when a call may clobber the register") {
    const std::string input =
        ".Lf:\n"
        "  ld r6, [r13-4]\n"
        "  call target\n"
        "  ld r6, [r13-4]\n"
        "  ret\n";
    const auto output = forward_frame_loads_across_blocks(input);
    CHECK(output.find("ld r6, [r13-4]") != output.rfind("ld r6, [r13-4]"));
}

TEST_CASE("KR232 reuses a frame address across a block boundary") {
    const std::string input =
        ".Lf:\n"
        "  mov r7, r13\n"
        "  sub r7, #4\n"
        "  jmp .Luse\n"
        ".Luse:\n"
        "  mov r7, r13\n"
        "  sub r7, #4\n"
        "  ld r6, [r7]\n"
        "  ret\n";
    const auto output = reuse_frame_addresses_across_blocks(input);
    CHECK(output.find("mov r7, r13") != std::string::npos);
    CHECK(output.find("mov r7, r13") == output.rfind("mov r7, r13"));
    CHECK(output.find("sub r7, #4") == output.rfind("sub r7, #4"));
}

TEST_CASE("KR232 folds a large frame address into one SP-relative lea") {
    const std::string input =
        ".Lf:\n"
        "  enter #16, #0\n"
        "  mov r7, r13\n"
        "  sub r7, #8\n"
        "  ld r6, [r7]\n"
        "  ret\n";
    const auto output = fold_frame_addresses_to_lea(input);
    CHECK(output.find("lea r7, [sp+8]") != std::string::npos);
    CHECK(output.find("sub r7, #8") == std::string::npos);
}

TEST_CASE("KR232 accounts for pushed arguments in the SP-relative lea") {
    const std::string input =
        ".Lf:\n"
        "  enter #16, #0\n"
        "  push r6\n"
        "  mov r7, r13\n"
        "  sub r7, #8\n"
        "  ld r6, [r7]\n"
        "  ret\n";
    const auto output = fold_frame_addresses_to_lea(input);
    CHECK(output.find("lea r7, [sp+12]") != std::string::npos);
}

TEST_CASE("KR232 folds a large frame address with debug directives") {
    const std::string input =
        ".text\n"
        "Game_run:\n"
        ".LGame_run.begin:\n"
        "  enter #364, #0\n"
        ".debug_var Game_run this -8 0 4\n"
        "  mov r7, r13\n"
        "  sub r7, #364\n"
        "  ld r6, [r7]\n"
        "  ret\n";
    const auto output = fold_frame_addresses_to_lea(input);
    CHECK(output.find("lea r7, [sp]") != std::string::npos);
}

TEST_CASE("KR232 keeps the pair when predecessor SP offsets differ") {
    const std::string input =
        ".Lf:\n"
        "  enter #16, #0\n"
        "  br .Ljoin\n"
        "  push r6\n"
        ".Ljoin:\n"
        "  mov r7, r13\n"
        "  sub r7, #8\n"
        "  ld r6, [r7]\n"
        "  ret\n";
    const auto output = fold_frame_addresses_to_lea(input);
    CHECK(output.find("sub r7, #8") != std::string::npos);
}

TEST_CASE("KR232 forwards a frame load through a loop back edge") {
    // The loop header has two predecessors: the entry edge and the back edge.
    // The back edge's exit is not known when the header is first visited, so a
    // join that waits for every predecessor leaves the header without a state
    // and never forwards anything in a loop. The optimistic join lets the header
    // take the entry state and narrows it once the back edge is known.
    const std::string input =
        ".text\n"
        "loopfn:\n"
        ".Lloopfn.begin:\n"
        ".debug_function loopfn loopfn 8 i32\n"
        "  enter #8, #0\n"
        "  st [r13-8], r6\n"
        "  bra .Lhead\n"
        ".Lbody:\n"
        "  bra .Lhead\n"
        ".Lhead:\n"
        "  ld r6, [r13-8]\n"
        "  bra .Lbody\n"
        ".Lexit:\n"
        "  ret\n"
        ".Lloopfn.end:\n";
    const auto output = forward_frame_loads_across_blocks(input);
    CHECK(output.find("ld r6, [r13-8]") == std::string::npos);
}

TEST_CASE("KR232 pointer reads ignore unaliased compiler frame slots") {
    // `worker` never forms the address of -8, so a pointer load cannot observe
    // it and the dead store goes. The same input without a `.debug_function`
    // record is hand-written assembly and keeps the conservative barrier (the
    // existing pointer-read test covers that case).
    const std::string input =
        ".text\n"
        "worker:\n"
        ".Lworker.begin:\n"
        ".debug_function worker worker 8 i32\n"
        "  enter #8, #0\n"
        "  st [r13-8], r6\n"
        "  ld r6, [r7]\n"
        "  ret\n"
        ".Lworker.end:\n";
    const auto output = eliminate_dead_frame_stores(input);
    CHECK(output.find("st [r13-8], r6") == std::string::npos);
}

TEST_CASE("KR232 keeps a frame store whose address the function formed") {
    // `lea r7, [r13-12]` forms the address of -12, so the pointer load through
    // R7 may observe it and the store survives.
    const std::string input =
        ".text\n"
        "worker:\n"
        ".Lworker.begin:\n"
        ".debug_function worker worker 12 i32\n"
        "  enter #12, #0\n"
        "  lea r7, [r13-12]\n"
        "  st [r13-12], r6\n"
        "  ld r6, [r7]\n"
        "  ret\n"
        ".Lworker.end:\n";
    const auto output = eliminate_dead_frame_stores(input);
    CHECK(output.find("st [r13-12], r6") != std::string::npos);
}

TEST_CASE("KR232 forwards loads across a pointer store to an unaliased slot") {
    // In compiler output a pointer store forgets only slots whose address the
    // function formed; with no formed address the R6 value of -8 survives it.
    const std::string input =
        ".text\n"
        "worker:\n"
        ".Lworker.begin:\n"
        ".debug_function worker worker 8 i32\n"
        "  enter #8, #0\n"
        "  st [r13-8], r6\n"
        "  ld r6, [r13-8]\n"
        "  st [r7], r3\n"
        "  ld r6, [r13-8]\n"
        "  ret\n"
        ".Lworker.end:\n";
    const auto output = forward_frame_loads_across_blocks(input);
    CHECK(output.find("ld r6, [r13-8]") == std::string::npos);
}

TEST_CASE("KR232 keeps a frame store in one arm of a branch") {
    // A ternary stores 42 in one arm and 1 in the other and loads the slot after
    // the join. The dead-store pass built its CFG from a slot-only analyzer that
    // recorded no branch targets, so both arms looked like straight-line
    // fall-through and the first arm's store was judged dead.
    const std::string input =
        ".Lf:\n"
        "  cmp r6, r7\n"
        "  beq .Lthen\n"
        "  bra .Lelse\n"
        ".Lthen:\n"
        "  ld r6, #42\n"
        "  st [r13-20], r6\n"
        "  bra .Ljoin\n"
        ".Lelse:\n"
        "  ld r6, #1\n"
        "  st [r13-20], r6\n"
        "  bra .Ljoin\n"
        ".Ljoin:\n"
        "  ld r2, [r13-20]\n"
        "  leave #0\n"
        "  ret\n";
    const auto output = eliminate_dead_frame_stores(input);
    CHECK(output.find("ld r6, #42") != std::string::npos);
    CHECK(output.find("ld r6, #1") != std::string::npos);
    CHECK(output.find("ld r2, [r13-20]") != std::string::npos);
}
