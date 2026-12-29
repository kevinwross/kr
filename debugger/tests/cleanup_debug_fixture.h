#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "fake_target.h"
#include "krdbg/debug_info.h"
#include "krdbg/session.h"

// A deterministic cleanup-entry program for the debugger's line stepping and
// breakpoint tests. It mirrors the line table for a C++ function with a
// destructor: a closing-brace cleanup entry (line 4) calls the destructor and
// resumes on the same line, then the return cleanup entry (line 5) calls the
// destructor and returns to the caller. Non-breakable exception-cleanup rows for
// the same lines follow the normal entries, as the compiler emits them.
namespace krdbg::test {

inline constexpr std::uint64_t kCleanupStatement = 0x1100;
inline constexpr std::uint64_t kCleanupSameLine = 0x1104;
inline constexpr std::uint64_t kClosingBraceEntry = 0x1108;
inline constexpr std::uint64_t kClosingBraceDestructorCall = 0x110C;
inline constexpr std::uint64_t kClosingBraceResume = 0x1110;
inline constexpr std::uint64_t kReturnEntry = 0x1114;
inline constexpr std::uint64_t kReturnDestructorCall = 0x1118;
inline constexpr std::uint64_t kReturnInstruction = 0x111C;
inline constexpr std::uint64_t kExceptionPadBrace = 0x1120;
inline constexpr std::uint64_t kExceptionPadReturn = 0x1124;
inline constexpr std::uint64_t kDestructorEntry = 0x1200;
inline constexpr std::uint64_t kDestructorBody = 0x1204;
inline constexpr std::uint64_t kDestructorReturn = 0x1208;
inline constexpr std::uint64_t kCallerAfterReturn = 0x1304;

inline DebugInfo make_cleanup_debug_info() {
    DebugInfo info;
    info.sources = {SourceFile{0, "cleanup.cpp", "cleanup.cpp"}};
    info.functions = {
        FunctionInfo{"main", "main", 0x1100, 0x1130, 0, 3},
        FunctionInfo{"Track::~Track", "Track_~Track", 0x1200, 0x1210, 0, 7},
        FunctionInfo{"_start", "_start", 0x1300, 0x1310, 0, 1},
    };
    info.lines = {
        LineInfo{kCleanupStatement, 0, 3, 0, true},
        LineInfo{kCleanupSameLine, 0, 3, 0, true},
        LineInfo{kClosingBraceEntry, 0, 4, 0, true},
        LineInfo{kClosingBraceDestructorCall, 0, 4, 0, true},
        LineInfo{kClosingBraceResume, 0, 4, 0, true},
        LineInfo{kReturnEntry, 0, 5, 0, true},
        LineInfo{kReturnDestructorCall, 0, 5, 0, true},
        LineInfo{kReturnInstruction, 0, 5, 0, true},
        LineInfo{kExceptionPadBrace, 0, 4, 0, false},
        LineInfo{kExceptionPadReturn, 0, 5, 0, false},
        LineInfo{kDestructorEntry, 0, 7, 1, true},
        LineInfo{kDestructorBody, 0, 8, 1, true},
        LineInfo{kDestructorReturn, 0, 7, 1, true},
        LineInfo{kCallerAfterReturn, 0, 2, 2, true},
    };
    return info;
}

// FakeTarget with a scripted cleanup sequence: the destructor calls push a
// return address and make `unwind()` publish the caller, so LineOver must skip
// the destructor while LineIn enters it. Every instruction is one line-table
// step apart; the only interesting transitions are the destructor calls,
// returns, and same-line cleanup records.
class CleanupTarget final : public FakeTarget {
public:
    CleanupTarget() = default;

    std::uint64_t pc() const override { return pc_; }
    bool set_pc(std::uint64_t pc) override {
        pc_ = pc;
        halted_ = false;
        return_stack_.clear();
        return true;
    }
    bool halted() const override { return halted_; }
    std::uint64_t instructions_executed() const override {
        return instructions_;
    }
    bool reset(std::string& error) override {
        (void)error;
        pc_ = kCleanupStatement;
        halted_ = false;
        instructions_ = 0;
        return_stack_.clear();
        return true;
    }

    StopResult step_instruction() override {
        if (halted_) {
            return StopResult{StopKind::Halted, "target is halted"};
        }
        ++instructions_;
        switch (pc_) {
        case kClosingBraceDestructorCall:
            return_stack_.push_back(kClosingBraceResume);
            pc_ = kDestructorEntry;
            break;
        case kClosingBraceResume:
            pc_ = kReturnEntry;
            break;
        case kReturnDestructorCall:
            return_stack_.push_back(kReturnInstruction);
            pc_ = kDestructorEntry;
            break;
        case kReturnInstruction:
            pc_ = kCallerAfterReturn;
            break;
        case kDestructorEntry:
            pc_ = kDestructorBody;
            break;
        case kDestructorBody:
            pc_ = kDestructorReturn;
            break;
        case kDestructorReturn:
            if (return_stack_.empty()) {
                halted_ = true;
                return StopResult{StopKind::Halted, "target is halted"};
            }
            pc_ = return_stack_.back();
            return_stack_.pop_back();
            break;
        case kCallerAfterReturn:
            halted_ = true;
            return StopResult{StopKind::Halted, "target is halted"};
        default:
            pc_ += 4;
            break;
        }
        return StopResult{StopKind::Retired, {}};
    }

    StopResult run(std::uint64_t budget) override {
        for (std::uint64_t index = 0; index < budget; ++index) {
            const StopResult step = step_instruction();
            if (step.kind != StopKind::Retired) {
                return step;
            }
        }
        return StopResult{StopKind::Retired, {}};
    }

    std::vector<RawFrame> unwind() const override {
        std::vector<RawFrame> frames;
        frames.push_back(RawFrame{pc_, 0x2100});
        for (auto it = return_stack_.rbegin(); it != return_stack_.rend();
             ++it) {
            frames.push_back(RawFrame{*it, 0x2100});
        }
        return frames;
    }

private:
    std::uint64_t pc_ = kCleanupStatement;
    std::uint64_t instructions_ = 0;
    bool halted_ = false;
    std::vector<std::uint64_t> return_stack_;
};

} // namespace krdbg::test
