#include "test_framework.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cleanup_debug_fixture.h"
#include "fake_debug_info.h"
#include "fake_target.h"
#include "krdbg/session.h"

using krdbg::BreakpointId;
using krdbg::DebugSession;
using krdbg::FakeTarget;
using krdbg::FrameView;
using krdbg::StepMode;
using krdbg::StopKind;
using krdbg::StopResult;
using krdbg::VariableView;

namespace {

// Advances 1 ms per call, so one step/run costs a deterministic 1 ms.
struct FakeClock {
    double seconds = 0.0;
    std::chrono::steady_clock::time_point now() {
        seconds += 0.001;
        return std::chrono::steady_clock::time_point(
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(seconds)));
    }
};

class Scene {
public:
    explicit Scene(bool with_clock = false) {
        auto target = std::make_unique<FakeTarget>();
        target_ = target.get();
        const auto reload =
            std::function<bool(krdbg::IDebugTarget&, std::string&)>{};
        if (with_clock) {
            session = std::make_unique<DebugSession>(
                std::move(target),
                std::optional<krdbg::DebugInfo>{krdbg::make_fake_debug_info()},
                reload, [this] { return clock.now(); });
        } else {
            session = std::make_unique<DebugSession>(
                std::move(target),
                std::optional<krdbg::DebugInfo>{krdbg::make_fake_debug_info()},
                reload);
        }
    }

    bool restart() {
        std::string error;
        return session->restart(error);
    }

    FakeTarget* target_ = nullptr;
    FakeClock clock;
    std::unique_ptr<DebugSession> session;
};

const VariableView* find_variable(const std::vector<VariableView>& variables,
                                  const std::string& name) {
    for (const VariableView& variable : variables) {
        if (variable.name == name) {
            return &variable;
        }
    }
    return nullptr;
}

// A model with one function (`main`, [0x1000, 0x1040)) and four locals:
// `in_range` has two overlapping gpr ranges, `outside` only its frame slot,
// `unusable` a slot the producer flagged unusable, and `held` an aggregate that
// is register-resident over [0x1000, 0x1010) and at -32 outside it.
krdbg::DebugInfo make_location_debug_info() {
    krdbg::DebugInfo info;
    info.target_id = 1;
    info.pointer_bits = 32;

    krdbg::TypeInfo int_type;
    int_type.name = "int";
    int_type.size = 4;
    krdbg::TypeInfo point_type;
    point_type.name = "Point";
    point_type.size = 8;
    point_type.kind = krdbg::TypeKind::Struct;
    point_type.members = {krdbg::MemberInfo{"x", 0, 0},
                          krdbg::MemberInfo{"y", 0, 4}};
    info.types = {int_type, point_type};
    info.type_by_name = {{"int", 0}, {"Point", 1}};

    info.functions = {
        krdbg::FunctionInfo{"main", "main", 0x1000, 0x1040, 0, 0, 0}};

    const auto local = [](const std::string& name, krdbg::TypeId type,
                          std::uint32_t size, std::int64_t offset,
                          krdbg::VariableFlags extra = 0) {
        krdbg::VariableInfo variable;
        variable.function = "main";
        variable.name = name;
        variable.type = type;
        variable.size = size;
        variable.location = krdbg::Location{krdbg::LocationKind::FrameOffset,
                                            offset, {}, 0, 0};
        variable.flags = krdbg::VariableLocal | extra;
        return variable;
    };
    info.variables = {
        local("in_range", 0, 4, -4),
        local("outside", 0, 4, -8),
        local("unusable", 0, 4, -12, krdbg::VariableSlotUnusable),
        local("held", 1, 8, -32),
    };
    info.locations = {
        krdbg::LocationInfo{"main", "held",
                            krdbg::Location{krdbg::LocationKind::Register, 0,
                                            "core", 5, 0},
                            0x1000, 0x1010},
        krdbg::LocationInfo{"main", "in_range",
                            krdbg::Location{krdbg::LocationKind::Register, 0,
                                            "gpr", 3, 0},
                            0x1000, 0x1010},
        krdbg::LocationInfo{"main", "in_range",
                            krdbg::Location{krdbg::LocationKind::Register, 0,
                                            "gpr", 4, 0},
                            0x1004, 0x1014},
    };
    return info;
}

std::uint64_t point_bits(int x, int y) {
    return static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) |
           (static_cast<std::uint64_t>(static_cast<std::uint32_t>(y)) << 32);
}

std::unique_ptr<DebugSession> make_location_session(FakeTarget** out) {
    auto target = std::make_unique<FakeTarget>();
    *out = target.get();
    const auto reload =
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{};
    return std::make_unique<DebugSession>(
        std::move(target),
        std::optional<krdbg::DebugInfo>{make_location_debug_info()}, reload);
}

// A model with one function and one by-value aggregate parameter `v` whose frame
// slot holds the object's address (KDBG v1.2, ADR 0067).
krdbg::DebugInfo make_indirect_debug_info() {
    krdbg::DebugInfo info;
    info.pointer_bits = 32;

    krdbg::TypeInfo int_type;
    int_type.name = "int";
    int_type.size = 4;
    krdbg::TypeInfo vec;
    vec.name = "Vec";
    vec.size = 8;
    vec.kind = krdbg::TypeKind::Struct;
    vec.members = {krdbg::MemberInfo{"x", 0, 0}, krdbg::MemberInfo{"y", 0, 4}};
    info.types = {int_type, vec};
    info.type_by_name = {{"int", 0}, {"Vec", 1}};

    info.functions = {
        krdbg::FunctionInfo{"sum_vec", "sum_vec", 0x1000, 0x1040, 0, 0, 0}};

    krdbg::VariableInfo v;
    v.function = "sum_vec";
    v.name = "v";
    v.type = 1;
    v.size = 8;
    v.location =
        krdbg::Location{krdbg::LocationKind::IndirectFrameOffset, -8, {}, 0, 0};
    v.flags = krdbg::VariableParam;
    info.variables = {v};
    return info;
}

// A tiny kr232-shaped program: `caller` calls `callee`, whose frame is built by
// ENTER rather than by CALL. Before that ENTER executes the frame pointer still
// belongs to the caller, so unwind() reports only the synthetic current frame
// (frameless caller) or skips the caller's frame entirely (framed caller). The
// callee's signature and first body instruction share source line 20, so a
// depth-only step signal stops there on the same line (or skips the body).
constexpr std::uint64_t kEnterStartEntry = 0x1F0;
constexpr std::uint64_t kEnterStartReturn = 0x200;
constexpr std::uint64_t kEnterStartAfterCall = 0x204;
constexpr std::uint64_t kEnterCallerEntry = 0x1000;
constexpr std::uint64_t kEnterCallerCall = 0x1004;
constexpr std::uint64_t kEnterCallerAfterCall = 0x1008;
constexpr std::uint64_t kEnterCallerNext = 0x100C;
constexpr std::uint64_t kEnterCallerEnd = 0x1020;
constexpr std::uint64_t kEnterCalleeEntry = 0x1100;
constexpr std::uint64_t kEnterCalleePreBody = 0x1104;
constexpr std::uint64_t kEnterCalleeBody = 0x1108;
constexpr std::uint64_t kEnterCalleeRet = 0x1110;
constexpr std::uint64_t kEnterCalleeEnd = 0x1120;
constexpr std::uint64_t kEnterCallerFp = 0x2100;
constexpr std::uint64_t kEnterCalleeFp = 0x2080;
// The frameless caller's stack pointer at the callee entry; it holds the
// pending CALL return address just as the kr232 stack does before ENTER.
constexpr std::uint64_t kEnterSyntheticSp = 0x20F0;

krdbg::DebugInfo make_enter_debug_info() {
    krdbg::DebugInfo info;
    info.pointer_bits = 32;
    info.sources = {krdbg::SourceFile{1, "enter.c", "enter.c"}};
    info.functions = {
        krdbg::FunctionInfo{"_start", "_start", kEnterStartEntry, 0x220, 1, 7, 0},
        krdbg::FunctionInfo{"caller", "caller", kEnterCallerEntry,
                            kEnterCallerEnd, 1, 4, 0},
        krdbg::FunctionInfo{"callee", "callee", kEnterCalleeEntry,
                            kEnterCalleeEnd, 1, 20, 8},
    };
    info.lines = {
        krdbg::LineInfo{kEnterStartEntry, 1, 7, 0},
        krdbg::LineInfo{kEnterStartReturn, 1, 7, 0},
        krdbg::LineInfo{kEnterStartAfterCall, 1, 8, 0},
        krdbg::LineInfo{kEnterCallerEntry, 1, 4, 1},
        krdbg::LineInfo{kEnterCallerCall, 1, 5, 1},
        krdbg::LineInfo{kEnterCallerAfterCall, 1, 6, 1},
        krdbg::LineInfo{kEnterCallerNext, 1, 7, 1},
        krdbg::LineInfo{kEnterCalleeEntry, 1, 20, 2},
        krdbg::LineInfo{kEnterCalleePreBody, 1, 20, 2},
        krdbg::LineInfo{kEnterCalleeBody, 1, 21, 2},
        krdbg::LineInfo{kEnterCalleeRet, 1, 22, 2},
    };
    return info;
}

class EnterTarget final : public krdbg::IDebugTarget {
public:
    EnterTarget() {
        const std::array<std::uint8_t, 4> pending{
            static_cast<std::uint8_t>(kEnterStartAfterCall & 0xFFU),
            static_cast<std::uint8_t>((kEnterStartAfterCall >> 8) & 0xFFU),
            static_cast<std::uint8_t>((kEnterStartAfterCall >> 16) & 0xFFU),
            static_cast<std::uint8_t>((kEnterStartAfterCall >> 24) & 0xFFU)};
        base_.write_memory(kEnterSyntheticSp, pending);
    }

    // Stop at the first callee instruction (before ENTER). `framed_caller`
    // says whether the caller had already built its own frame.
    void start_at_callee_entry(bool framed_caller) {
        pc_ = kEnterCalleeEntry;
        caller_framed_ = framed_caller;
        caller_frame_built_ = framed_caller;
        callee_frame_built_ = false;
        halted_ = false;
        executed_ = 0;
    }

    // Stop in the caller on its call line, with the caller's frame built.
    void start_at_caller_call() {
        pc_ = kEnterCallerCall;
        caller_framed_ = true;
        caller_frame_built_ = true;
        callee_frame_built_ = false;
        halted_ = false;
        executed_ = 0;
    }

    // Stop on the callee's RET, after its LEAVE restored the caller's FP.
    void start_at_callee_return(bool framed_caller) {
        pc_ = kEnterCalleeRet;
        caller_framed_ = framed_caller;
        caller_frame_built_ = framed_caller;
        callee_frame_built_ = false;
        halted_ = false;
        executed_ = 0;
    }

    const krdbg::TargetLayout& layout(std::uint32_t context) const override {
        return base_.layout(context);
    }
    std::vector<krdbg::ContextInfo> contexts() const override {
        return base_.contexts();
    }
    bool select_context(std::uint32_t id) override {
        return base_.select_context(id);
    }
    std::uint32_t current_context() const override {
        return base_.current_context();
    }
    krdbg::StopResult step_instruction() override {
        if (halted_) {
            return krdbg::StopResult{krdbg::StopKind::Halted, "target is halted"};
        }
        ++executed_;
        switch (pc_) {
        case kEnterCallerEntry:
            caller_frame_built_ = true;
            pc_ = kEnterCallerCall;
            break;
        case kEnterCallerCall:
            pc_ = kEnterCalleeEntry;
            break;
        case kEnterCalleeEntry:
            // ENTER builds the callee's frame and moves past the instruction.
            callee_frame_built_ = true;
            pc_ = kEnterCalleePreBody;
            break;
        case kEnterCalleePreBody:
            pc_ = kEnterCalleeBody;
            break;
        case kEnterCalleeBody:
            // Model the LEAVE half here; the frame pointer is restored before
            // the RET instruction at kEnterCalleeRet.
            callee_frame_built_ = false;
            pc_ = kEnterCalleeRet;
            break;
        case kEnterCalleeRet:
            pc_ = caller_framed_ ? kEnterCallerAfterCall
                                 : kEnterStartAfterCall;
            break;
        case kEnterCallerAfterCall:
            pc_ = kEnterCallerNext;
            break;
        case kEnterCallerNext:
            caller_frame_built_ = false;
            pc_ = kEnterStartReturn;
            break;
        case kEnterStartReturn:
            pc_ = kEnterStartAfterCall;
            break;
        case kEnterStartAfterCall:
            halted_ = true;
            return krdbg::StopResult{krdbg::StopKind::Halted, "halted"};
        default:
            halted_ = true;
            return krdbg::StopResult{krdbg::StopKind::Halted, "halted"};
        }
        return krdbg::StopResult{krdbg::StopKind::Retired, {}};
    }
    krdbg::StopResult run(std::uint64_t budget) override {
        for (std::uint64_t index = 0; index < budget; ++index) {
            const krdbg::StopResult step = step_instruction();
            if (step.kind != krdbg::StopKind::Retired) {
                return step;
            }
        }
        return krdbg::StopResult{krdbg::StopKind::Retired, {}};
    }
    bool halted() const override { return halted_; }
    std::uint64_t pc() const override { return pc_; }
    bool set_pc(std::uint64_t pc) override {
        pc_ = pc;
        halted_ = false;
        return true;
    }
    std::uint64_t instructions_executed() const override { return executed_; }
    bool reset(std::string& error) override {
        (void)error;
        pc_ = kEnterStartEntry;
        caller_framed_ = false;
        caller_frame_built_ = false;
        callee_frame_built_ = false;
        halted_ = false;
        executed_ = 0;
        return true;
    }
    bool read_value(std::string_view group, int index,
                    krdbg::ScalarValue& value) const override {
        return base_.read_value(group, index, value);
    }
    bool write_value(std::string_view group, int index,
                     krdbg::ScalarValue value) override {
        return base_.write_value(group, index, value);
    }
    bool read_flags(std::uint64_t& bits) const override {
        return base_.read_flags(bits);
    }
    bool write_flags(std::uint64_t bits) override {
        return base_.write_flags(bits);
    }
    bool read_matrix(std::string_view group, int row, int column,
                     float& value) const override {
        return base_.read_matrix(group, row, column, value);
    }
    bool write_matrix(std::string_view group, int row, int column,
                      float value) override {
        return base_.write_matrix(group, row, column, value);
    }
    bool read_memory(std::uint64_t address,
                     std::span<std::uint8_t> out) const override {
        return base_.read_memory(address, out);
    }
    bool write_memory(std::uint64_t address,
                      std::span<const std::uint8_t> in) override {
        return base_.write_memory(address, in);
    }
    bool disassemble(std::uint64_t address,
                     krdbg::InstructionView& out) const override {
        return base_.disassemble(address, out);
    }
    std::vector<krdbg::RawFrame> unwind() const override {
        std::vector<krdbg::RawFrame> frames;
        if (pc_ >= kEnterCalleeEntry && pc_ < kEnterCalleeEnd) {
            if (callee_frame_built_) {
                frames.push_back(krdbg::RawFrame{pc_, kEnterCalleeFp});
                if (caller_framed_) {
                    frames.push_back(krdbg::RawFrame{kEnterCallerAfterCall,
                                                     kEnterCallerFp});
                    frames.push_back(
                        krdbg::RawFrame{kEnterStartReturn, 0});
                } else {
                    frames.push_back(
                        krdbg::RawFrame{kEnterStartAfterCall, 0});
                }
            } else if (caller_framed_) {
                // FP still belongs to the caller: [FP+4] is the caller's own
                // return address, so the real caller is skipped.
                frames.push_back(krdbg::RawFrame{pc_, kEnterCallerFp});
                frames.push_back(krdbg::RawFrame{kEnterStartReturn, 0});
            } else {
                frames.push_back(krdbg::RawFrame{pc_, kEnterSyntheticSp});
            }
            return frames;
        }
        if (pc_ >= kEnterCallerEntry && pc_ < kEnterCallerEnd) {
            if (caller_frame_built_) {
                frames.push_back(krdbg::RawFrame{pc_, kEnterCallerFp});
                frames.push_back(krdbg::RawFrame{kEnterStartReturn, 0});
            } else {
                frames.push_back(krdbg::RawFrame{pc_, kEnterSyntheticSp});
            }
            return frames;
        }
        frames.push_back(krdbg::RawFrame{pc_, kEnterSyntheticSp});
        return frames;
    }

private:
    FakeTarget base_;
    std::uint64_t pc_ = kEnterStartEntry;
    std::uint64_t executed_ = 0;
    bool halted_ = false;
    bool caller_framed_ = false;
    bool caller_frame_built_ = false;
    bool callee_frame_built_ = false;
};

std::unique_ptr<DebugSession> make_enter_session(EnterTarget** out) {
    auto target = std::make_unique<EnterTarget>();
    *out = target.get();
    const auto reload =
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{};
    return std::make_unique<DebugSession>(
        std::move(target),
        std::optional<krdbg::DebugInfo>{make_enter_debug_info()}, reload);
}

} // namespace

KRDBG_TEST(session_line_stepping_in_over_and_out) {
    Scene scene;

    CHECK(scene.target_->set_pc(0x1008));
    StopResult result = scene.session->step(StepMode::LineIn);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x1018U);
    CHECK_EQ(scene.session->call_stack().size(), 2U);
    CHECK_EQ(scene.session->line_at(scene.target_->pc())->line, 3U);

    CHECK(scene.restart());
    CHECK(scene.target_->set_pc(0x1008));
    result = scene.session->step(StepMode::LineOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x100CU);
    CHECK_EQ(scene.session->call_stack().size(), 1U);
    CHECK_EQ(scene.session->line_at(scene.target_->pc())->line, 7U);

    CHECK(scene.restart());
    CHECK(scene.target_->set_pc(0x1008));
    CHECK_EQ(scene.session->step(StepMode::Instruction).kind, StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x1018U);
    result = scene.session->step(StepMode::LineOut);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x100CU);
    CHECK_EQ(scene.session->call_stack().size(), 1U);

    CHECK(scene.restart());
    CHECK(scene.target_->set_pc(0x1008));
    result = scene.session->step(StepMode::InstructionOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x100CU);

    CHECK(scene.restart());
    CHECK(scene.target_->set_pc(0x1008));
    CHECK_EQ(scene.session->step(StepMode::Instruction).kind, StopKind::Retired);
    result = scene.session->step(StepMode::InstructionOut);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x100CU);

    // Over a non-call line stops at the next line.
    CHECK(scene.restart());
    CHECK(scene.target_->set_pc(0x1004));
    result = scene.session->step(StepMode::LineOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x1008U);
}

// At a kr232 function entry the frame is still the caller's until ENTER runs.
// Stepping in or over must not mistake that ENTER for a call: over/into move
// to the next source line, and into does not stop on the entry line again.
KRDBG_TEST(session_line_stepping_from_a_kr232_enter_entry) {
    EnterTarget* target = nullptr;
    const std::unique_ptr<DebugSession> session = make_enter_session(&target);

    target->start_at_callee_entry(true);
    StopResult result = session->step(StepMode::LineIn);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(target->pc(), kEnterCalleeBody);
    CHECK_EQ(session->line_at(target->pc())->line, 21U);

    target->start_at_callee_entry(true);
    result = session->step(StepMode::LineOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(target->pc(), kEnterCalleeBody);
    CHECK_EQ(session->line_at(target->pc())->line, 21U);

    // The same call entered from inside the caller is still skipped.
    target->start_at_caller_call();
    result = session->step(StepMode::LineOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(target->pc(), kEnterCallerAfterCall);
    CHECK_EQ(session->line_at(target->pc())->line, 6U);
    CHECK_EQ(session->call_stack().size(), 2U);
}

KRDBG_TEST(session_instruction_stepping_from_a_kr232_enter_entry) {
    EnterTarget* target = nullptr;
    const std::unique_ptr<DebugSession> session = make_enter_session(&target);

    target->start_at_callee_entry(true);
    StopResult result = session->step(StepMode::InstructionOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    // ENTER is one instruction in the same function: over stops after it, not
    // after the callee returns.
    CHECK_EQ(target->pc(), kEnterCalleePreBody);
}

// Stepping over/into a function's return line must stop in its caller. The
// caller is a different function, which a depth-only "inside call" test would
// mistake for a callee and run through to the next change.
KRDBG_TEST(session_line_stepping_over_a_function_return_reaches_the_caller) {
    EnterTarget* target = nullptr;
    const std::unique_ptr<DebugSession> session = make_enter_session(&target);

    target->start_at_callee_return(true);
    StopResult result = session->step(StepMode::LineOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(target->pc(), kEnterCallerAfterCall);
    CHECK_EQ(session->line_at(target->pc())->line, 6U);

    target->start_at_callee_return(true);
    result = session->step(StepMode::InstructionOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(target->pc(), kEnterCallerAfterCall);

    // The same with a caller that has no frame of its own.
    target->start_at_callee_return(false);
    result = session->step(StepMode::LineOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(target->pc(), kEnterStartAfterCall);
    CHECK_EQ(session->line_at(target->pc())->line, 8U);
}

// Stepping out from a callee entry before ENTER must land after the CALL in
// the real caller. Frames[1] is the caller's return address there, so the old
// exact return-PC walk skipped the caller (or reported no caller at all).
KRDBG_TEST(session_step_out_from_a_kr232_enter_entry) {
    EnterTarget* target = nullptr;
    const std::unique_ptr<DebugSession> session = make_enter_session(&target);

    target->start_at_callee_entry(true);
    StopResult result = session->step(StepMode::LineOut);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(target->pc(), kEnterCallerAfterCall);
    CHECK_EQ(session->line_at(target->pc())->line, 6U);
    const std::vector<FrameView> frames = session->call_stack();
    CHECK_EQ(frames.size(), 2U);
    if (frames.size() >= 2) {
        CHECK_EQ(frames[0].function, "caller");
        CHECK_EQ(frames[1].function, "_start");
    }

    target->start_at_callee_entry(true);
    result = session->step(StepMode::InstructionOut);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(target->pc(), kEnterCallerAfterCall);

    // A caller without a frame of its own leaves unwind() publishing only the
    // synthetic current frame. The caller still exists: step out reaches its
    // return address instead of reporting "no caller frame".
    target->start_at_callee_entry(false);
    result = session->step(StepMode::LineOut);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(target->pc(), kEnterStartAfterCall);
    CHECK_EQ(session->line_at(target->pc())->line, 8U);
    const std::vector<FrameView> start_frames = session->call_stack();
    CHECK(!start_frames.empty());
    if (!start_frames.empty()) {
        CHECK_EQ(start_frames[0].function, "_start");
    }
}

KRDBG_TEST(session_step_out_from_the_outermost_entry_still_stops) {
    Scene scene;
    CHECK(scene.target_->set_pc(0x1000));
    StopResult result = scene.session->step(StepMode::LineOut);
    CHECK_EQ(result.kind, StopKind::Interrupted);
    CHECK_EQ(result.message, "no caller frame");
    CHECK_EQ(scene.target_->pc(), 0x1000U);

    result = scene.session->step(StepMode::InstructionOut);
    CHECK_EQ(result.kind, StopKind::Interrupted);
    CHECK_EQ(result.message, "no caller frame");
    CHECK_EQ(scene.target_->pc(), 0x1000U);
}

KRDBG_TEST(session_breakpoints_disable_and_run_to) {
    Scene scene;
    const BreakpointId id = scene.session->add_address_breakpoint(0x1008);
    CHECK(id != krdbg::kInvalidBreakpoint);
    CHECK_EQ(scene.session->breakpoints().size(), 1U);

    StopResult result = scene.session->run(100);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(result.message, "breakpoint");
    CHECK_EQ(scene.target_->pc(), 0x1008U);
    CHECK_EQ(scene.session->stats().instructions, 2U);

    scene.session->set_breakpoint_enabled(id, false);
    CHECK(scene.restart());
    result = scene.session->run(2);
    CHECK_EQ(result.kind, StopKind::Budget);
    CHECK_EQ(scene.target_->pc(), 0x1008U);

    scene.session->set_breakpoint_enabled(id, true);
    scene.session->remove_breakpoint(id);
    CHECK(scene.session->breakpoints().empty());

    const BreakpointId line = scene.session->add_line_breakpoint("main.c", 6);
    CHECK(line != krdbg::kInvalidBreakpoint);
    CHECK_EQ(scene.session->breakpoints().front().address, 0x1008U);
    CHECK(scene.restart());
    result = scene.session->run(100);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x1008U);
    scene.session->remove_breakpoint(line);
    CHECK(scene.session->breakpoints().empty());

    CHECK(scene.restart());
    result = scene.session->run_to_address(0x101C);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x101CU);
    CHECK(scene.session->breakpoints().empty());

    CHECK(scene.restart());
    result = scene.session->run_to_line("main.c", 5);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x1004U);
    CHECK(scene.session->breakpoints().empty());
}

KRDBG_TEST(session_unresolved_run_to_line_does_not_execute) {
    Scene scene;
    const std::uint64_t before_pc = scene.target_->pc();
    const std::uint64_t before_executed =
        scene.target_->instructions_executed();

    // A missing file and a line with no line-table record both have nothing to
    // run to. The guard must not execute at all, and the temporary breakpoint
    // must not be left behind.
    for (const auto& [file, line] :
         std::vector<std::pair<std::string, int>>{{"missing.c", 1},
                                                  {"main.c", 9999}}) {
        const StopResult result = scene.session->run_to_line(file, line);
        CHECK_EQ(result.kind, StopKind::Unresolved);
        CHECK(result.message.find("no executable address") !=
              std::string::npos);
        CHECK_EQ(scene.target_->pc(), before_pc);
        CHECK_EQ(scene.target_->instructions_executed(), before_executed);
        CHECK_EQ(scene.session->stats().instructions, 0U);
        CHECK(scene.session->breakpoints().empty());
    }
}

KRDBG_TEST(session_line_breakpoint_arms_every_cloned_location) {
    // The compiler emits one copy of a member function per derived type; each
    // copy repeats the source line. A line breakpoint must arm at every record,
    // not only the first, or only the clone the compiler happened to emit first
    // can ever stop.
    auto target = std::make_unique<FakeTarget>();
    FakeTarget* raw = target.get();
    krdbg::DebugInfo info = krdbg::make_fake_debug_info();
    // A second function range repeating the same source line, like a compiler
    // clone for another derived type.
    info.functions.push_back(
        krdbg::FunctionInfo{"main_clone", "main_clone", 0x1028, 0x1030, 1, 6});
    info.lines.push_back(krdbg::LineInfo{0x1028, 1, 6, 0});
    const std::unique_ptr<DebugSession> session = std::make_unique<DebugSession>(
        std::move(target), std::optional<krdbg::DebugInfo>{info},
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
    const BreakpointId id = session->add_line_breakpoint("main.c", 6);
    CHECK(id != krdbg::kInvalidBreakpoint);
    CHECK_EQ(session->breakpoints().front().address, 0x1008U);
    CHECK(raw->set_pc(0x1028));
    const StopResult result = session->run(1);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(result.message, "breakpoint");
    CHECK_EQ(raw->pc(), 0x1028U);
}

KRDBG_TEST(session_line_breakpoint_skips_non_breakable_cleanup_records) {
    auto target = std::make_unique<FakeTarget>();
    krdbg::DebugInfo info = krdbg::make_fake_debug_info();
    // An earlier record for the same line in main comes from an exception-cleanup
    // copy. It remains source information but must not become the breakpoint.
    info.lines.insert(info.lines.begin(),
                      krdbg::LineInfo{0x1000, 1, 6, 0, false});
    const std::unique_ptr<DebugSession> session = std::make_unique<DebugSession>(
        std::move(target), std::optional<krdbg::DebugInfo>{info},
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
    const BreakpointId id = session->add_line_breakpoint("main.c", 6);
    CHECK(id != krdbg::kInvalidBreakpoint);
    const std::vector<krdbg::BreakpointView> breakpoints = session->breakpoints();
    CHECK_EQ(breakpoints.size(), 1U);
    if (!breakpoints.empty()) {
        CHECK_EQ(breakpoints.front().address, 0x1008U);
        CHECK_EQ(breakpoints.front().addresses.size(), 1U);
        if (!breakpoints.front().addresses.empty()) {
            CHECK_EQ(breakpoints.front().addresses[0], 0x1008U);
        }
    }
}

KRDBG_TEST(session_cleanup_entry_line_stepping_stops_once) {
    auto target = std::make_unique<krdbg::test::CleanupTarget>();
    krdbg::test::CleanupTarget* raw = target.get();
    const std::unique_ptr<DebugSession> session = std::make_unique<DebugSession>(
        std::move(target),
        std::optional<krdbg::DebugInfo>{krdbg::test::make_cleanup_debug_info()},
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{});

    // Non-breakable exception-cleanup rows remain source information but the
    // resolver picks the normal cleanup entries for the brace and return lines.
    const krdbg::LineInfo* pad =
        session->line_at(krdbg::test::kExceptionPadBrace);
    CHECK(pad != nullptr);
    if (pad != nullptr) {
        CHECK_EQ(pad->line, 4U);
        CHECK(!pad->breakable);
    }
    const BreakpointId brace =
        session->add_line_breakpoint("cleanup.cpp", 4);
    const BreakpointId ret = session->add_line_breakpoint("cleanup.cpp", 5);
    const std::vector<krdbg::BreakpointView> resolved =
        session->breakpoints();
    CHECK_EQ(resolved.size(), 2U);
    if (resolved.size() == 2U) {
        CHECK_EQ(resolved[0].address, krdbg::test::kClosingBraceEntry);
        CHECK_EQ(resolved[1].address, krdbg::test::kReturnEntry);
    }
    session->remove_breakpoint(brace);
    session->remove_breakpoint(ret);

    // Stepping over the statement before the closing brace stops at the brace
    // cleanup entry; a second step leaves the same-line cleanup instructions
    // (and the destructor call) once, without a same-line double stop.
    raw->set_pc(krdbg::test::kCleanupStatement);
    StopResult result = session->step(StepMode::LineOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(raw->pc(), krdbg::test::kClosingBraceEntry);
    CHECK_EQ(session->line_at(raw->pc())->line, 4U);
    result = session->step(StepMode::LineOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(raw->pc(), krdbg::test::kReturnEntry);
    CHECK_EQ(session->line_at(raw->pc())->line, 5U);
    // The return cleanup entry is also crossed once: the destructor is skipped
    // and the step lands in the caller instead of stopping again on line 5.
    result = session->step(StepMode::LineOver);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(raw->pc(), krdbg::test::kCallerAfterReturn);
    CHECK_EQ(session->line_at(raw->pc())->line, 2U);

    // Line-in also stops at the brace cleanup entry once; the next line-in
    // enters the destructor at its own source line.
    raw->set_pc(krdbg::test::kCleanupStatement);
    result = session->step(StepMode::LineIn);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(raw->pc(), krdbg::test::kClosingBraceEntry);
    CHECK_EQ(session->line_at(raw->pc())->line, 4U);
    result = session->step(StepMode::LineIn);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(raw->pc(), krdbg::test::kDestructorEntry);
    CHECK_EQ(session->line_at(raw->pc())->line, 7U);
}

KRDBG_TEST(session_call_stack_and_frame_selection) {
    Scene scene;
    CHECK(scene.target_->set_pc(0x1008));
    CHECK_EQ(scene.session->step(StepMode::Instruction).kind, StopKind::Retired);

    const std::vector<FrameView> stack = scene.session->call_stack();
    CHECK_EQ(stack.size(), 2U);
    CHECK_EQ(stack[0].function, "util_add");
    CHECK_EQ(stack[0].pc, 0x1018U);
    CHECK_EQ(stack[0].frame_base, 0x2080U);
    CHECK_EQ(stack[1].function, "main");
    CHECK_EQ(stack[1].pc, 0x100CU);
    CHECK_EQ(stack[1].frame_base, 0x2100U);

    const std::vector<VariableView> util_locals = scene.session->locals(0);
    CHECK_EQ(util_locals.size(), 2U);
    CHECK(find_variable(util_locals, "a") != nullptr);
    CHECK(find_variable(util_locals, "b") != nullptr);
    const std::vector<VariableView> main_locals = scene.session->locals(1);
    CHECK_EQ(main_locals.size(), 6U);
    CHECK(find_variable(main_locals, "total") != nullptr);
    CHECK(find_variable(main_locals, "held") != nullptr);

    std::vector<krdbg::RawFrame> deep;
    for (int index = 0; index < 100; ++index) {
        deep.push_back(krdbg::RawFrame{0x1000, 0x2000});
    }
    scene.target_->set_callers(std::move(deep));
    CHECK_EQ(scene.session->call_stack().size(), 64U);
}

KRDBG_TEST(session_locals_globals_and_members) {
    Scene scene;
    CHECK(scene.target_->write_value("gpr", 0,
                                     krdbg::ScalarValue{42, 32}));
    const std::array<std::uint8_t, 4> total{7, 0, 0, 0};
    CHECK(scene.target_->write_memory(0x20FC, total));
    const std::array<std::uint8_t, 8> origin{3, 0, 0, 0, 4, 0, 0, 0};
    CHECK(scene.target_->write_memory(0x20F0, origin));
    const std::array<std::uint8_t, 16> array_values{
        1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0};
    CHECK(scene.target_->write_memory(0x20E0, array_values));
    const std::array<std::uint8_t, 4> pointer{0xF0, 0x20, 0x00, 0x00};
    CHECK(scene.target_->write_memory(0x20D8, pointer));
    const std::array<std::uint8_t, 4> global{9, 0, 0, 0};
    CHECK(scene.target_->write_memory(0x2000, global));
    CHECK(scene.target_->write_value(
        "core", 5, krdbg::ScalarValue{0x0000000200000001ULL, 64}));

    const std::vector<VariableView> locals = scene.session->locals(0);
    const VariableView* argc = find_variable(locals, "argc");
    CHECK(argc != nullptr);
    CHECK(argc != nullptr && argc->value == "42");
    const VariableView* total_view = find_variable(locals, "total");
    CHECK(total_view != nullptr && total_view->value == "7");
    const VariableView* origin_view = find_variable(locals, "origin");
    CHECK(origin_view != nullptr && origin_view->value == "{...}");
    CHECK(origin_view != nullptr && origin_view->has_children);
    const VariableView* values_view = find_variable(locals, "values");
    CHECK(values_view != nullptr && values_view->value == "[4]");
    const VariableView* held_view = find_variable(locals, "held");
    CHECK(held_view != nullptr && held_view->value == "{...}");

    CHECK(origin_view != nullptr);
    if (origin_view != nullptr) {
        const std::vector<krdbg::MemberView> members =
            scene.session->members(*origin_view);
        CHECK_EQ(members.size(), 2U);
        CHECK_EQ(members[0].name, "x");
        CHECK_EQ(members[0].value, "3");
        CHECK_EQ(members[1].name, "y");
        CHECK_EQ(members[1].value, "4");
    }
    CHECK(held_view != nullptr);
    if (held_view != nullptr) {
        const std::vector<krdbg::MemberView> members =
            scene.session->members(*held_view);
        CHECK_EQ(members.size(), 2U);
        CHECK_EQ(members[0].value, "1");
        CHECK_EQ(members[1].value, "2");
    }

    CHECK(values_view != nullptr);
    if (values_view != nullptr) {
        const std::vector<krdbg::MemberView> elements =
            scene.session->members(*values_view);
        CHECK_EQ(elements.size(), 4U);
        CHECK_EQ(elements[0].name, "[0]");
        CHECK_EQ(elements[0].value, "1");
        CHECK_EQ(elements[3].value, "4");
    }
    const VariableView* pointer_view = find_variable(locals, "ptr");
    CHECK(pointer_view != nullptr);
    if (pointer_view != nullptr) {
        CHECK(pointer_view->has_children);
        const std::vector<krdbg::MemberView> pointed =
            scene.session->members(*pointer_view);
        CHECK_EQ(pointed.size(), 1U);
        CHECK_EQ(pointed[0].name, "*");
        CHECK_EQ(pointed[0].value, "{...}");
        CHECK(pointed[0].has_children);
        // The pointed-to aggregate carries its bytes, so expanding the member
        // (ptr -> * -> x/y) works without re-reading the pointer variable.
        const std::vector<krdbg::MemberView> nested =
            scene.session->members(pointed[0]);
        CHECK_EQ(nested.size(), 2U);
        if (nested.size() == 2U) {
            CHECK_EQ(nested[0].name, "x");
            CHECK_EQ(nested[0].value, "3");
            CHECK_EQ(nested[1].name, "y");
            CHECK_EQ(nested[1].value, "4");
        }
    }

    const std::vector<VariableView> globals = scene.session->globals();
    const VariableView* counter = find_variable(globals, "global_counter");
    CHECK(counter != nullptr && counter->value == "9");

    CHECK(scene.target_->set_pc(0x1008));
    CHECK_EQ(scene.session->step(StepMode::Instruction).kind, StopKind::Retired);
    CHECK(scene.target_->write_value("gpr", 0, krdbg::ScalarValue{11, 32}));
    CHECK(scene.target_->write_value("gpr", 1, krdbg::ScalarValue{22, 32}));
    const std::vector<VariableView> util_locals = scene.session->locals(0);
    const VariableView* a = find_variable(util_locals, "a");
    const VariableView* b = find_variable(util_locals, "b");
    CHECK(a != nullptr && a->value == "11");
    CHECK(b != nullptr && b->value == "22");
}

KRDBG_TEST(session_member_pointer_and_nested_aggregates_expand_recursively) {
    krdbg::DebugInfo info = krdbg::make_fake_debug_info();
    krdbg::TypeInfo holder;
    holder.name = "Holder";
    holder.size = 4;
    holder.kind = krdbg::TypeKind::Struct;
    holder.members = {krdbg::MemberInfo{"point", 2, 0}};
    info.types.push_back(holder);
    const krdbg::TypeId holder_id =
        static_cast<krdbg::TypeId>(info.types.size() - 1);
    krdbg::TypeInfo holder_pointer;
    holder_pointer.name = "Holder*";
    holder_pointer.size = 4;
    holder_pointer.kind = krdbg::TypeKind::Pointer;
    holder_pointer.element = holder_id;
    info.types.push_back(holder_pointer);
    info.type_by_name["Holder"] = holder_id;
    info.type_by_name["Holder*"] =
        static_cast<krdbg::TypeId>(info.types.size() - 1);

    auto target = std::make_unique<krdbg::FakeTarget>();
    krdbg::FakeTarget* raw = target.get();
    CHECK(raw->write_memory(0x3000, std::array<std::uint8_t, 4>{0x10, 0x30, 0, 0}));
    CHECK(raw->write_memory(
        0x3010, std::array<std::uint8_t, 8>{3, 0, 0, 0, 4, 0, 0, 0}));
    krdbg::DebugSession session(
        std::move(target), std::optional<krdbg::DebugInfo>{info},
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{});

    krdbg::MemberView holder_view;
    holder_view.name = "h";
    holder_view.type = holder_id;
    holder_view.type_name = "Holder";
    holder_view.value = "{...}";
    holder_view.has_children = true;
    holder_view.storage = {0x10, 0x30, 0, 0};
    const std::vector<krdbg::MemberView> fields = session.members(holder_view);
    CHECK_EQ(fields.size(), 1U);
    if (fields.size() == 1U) {
        CHECK_EQ(fields[0].name, std::string("point"));
        CHECK(fields[0].has_children);
        CHECK(fields[0].value.find("3010") != std::string::npos);
        const std::vector<krdbg::MemberView> pointed =
            session.members(fields[0]);
        CHECK_EQ(pointed.size(), 1U);
        if (pointed.size() == 1U) {
            CHECK_EQ(pointed[0].name, std::string("*"));
            CHECK(pointed[0].has_children);
            const std::vector<krdbg::MemberView> xy =
                session.members(pointed[0]);
            CHECK_EQ(xy.size(), 2U);
            if (xy.size() == 2U) {
                CHECK_EQ(xy[0].name, std::string("x"));
                CHECK_EQ(xy[0].value, std::string("3"));
                CHECK_EQ(xy[1].name, std::string("y"));
                CHECK_EQ(xy[1].value, std::string("4"));
            }
        }
    }
}

KRDBG_TEST(session_source_switches_with_the_frame) {
    Scene scene;
    CHECK(scene.target_->set_pc(0x1008));
    CHECK_EQ(scene.session->step(StepMode::Instruction).kind, StopKind::Retired);

    const krdbg::LineInfo* line = scene.session->line_at(0x1018);
    CHECK(line != nullptr);
    CHECK(line != nullptr && line->line == 3U);
    CHECK(line != nullptr && line->source == 2U);
    CHECK_EQ(scene.session->function_at(0x1018)->name, "util_add");
    CHECK(scene.session->source_for("util.c") != nullptr);
    CHECK_EQ(scene.session->info().sources.size(), 2U);

    CHECK_EQ(scene.session->locals(0).size(), 2U);
    CHECK_EQ(scene.session->locals(1).size(), 6U);
}

KRDBG_TEST(session_stats_use_the_injected_clock_and_reset) {
    Scene scene(true);
    StopResult result = scene.session->run(3);
    CHECK_EQ(result.kind, StopKind::Budget);
    krdbg::ExecutionStats stats = scene.session->stats();
    CHECK_EQ(stats.instructions, 3U);
    CHECK(std::abs(stats.run_seconds - 0.001) < 1e-9);
    CHECK(std::abs(stats.instructions_per_second() - 3000.0) < 1e-6);

    const std::uint64_t pc = scene.target_->pc();
    const BreakpointId id = scene.session->add_address_breakpoint(0x101C);
    scene.session->reset_stats();
    stats = scene.session->stats();
    CHECK_EQ(stats.instructions, 0U);
    CHECK(std::abs(stats.run_seconds) < 1e-12);
    CHECK_EQ(scene.target_->pc(), pc);
    CHECK_EQ(scene.session->breakpoints().size(), 1U);

    result = scene.session->run(2);
    CHECK_EQ(result.kind, StopKind::Retired);
    CHECK_EQ(scene.session->stats().instructions, 1U);
    CHECK(std::abs(scene.session->stats().run_seconds - 0.001) < 1e-9);
    scene.session->remove_breakpoint(id);

    CHECK(scene.restart());
    CHECK_EQ(scene.target_->pc(), 0x1000U);
    CHECK_EQ(scene.session->stats().instructions, 0U);

    scene.target_->set_halted(true);
    result = scene.session->run(1);
    CHECK_EQ(result.kind, StopKind::Halted);
    CHECK_EQ(scene.session->stats().instructions, 0U);
}

KRDBG_TEST(session_step_guard_stops_a_stuck_target) {
    Scene scene;
    scene.target_->set_step_stuck(true);
    const StopResult result = scene.session->step(StepMode::LineIn);
    CHECK_EQ(result.kind, StopKind::Budget);
    CHECK_EQ(result.message, "step guard");
    CHECK(scene.session->stats().instructions > 100000U);
    CHECK(scene.session->pause());
}

KRDBG_TEST(session_restart_and_replace_preserve_breakpoints) {
    Scene scene;
    CHECK(scene.session->add_address_breakpoint(0x1008) !=
          krdbg::kInvalidBreakpoint);
    CHECK(scene.session->add_line_breakpoint("main.c", 6) !=
          krdbg::kInvalidBreakpoint);
    CHECK(scene.session->run(2).kind == StopKind::Budget);

    CHECK(scene.restart());
    CHECK_EQ(scene.target_->pc(), 0x1000U);
    CHECK_EQ(scene.session->breakpoints().size(), 2U);
    CHECK_EQ(scene.session->stats().instructions, 0U);

    auto replacement = std::make_unique<FakeTarget>();
    FakeTarget* replacement_target = replacement.get();
    scene.session->replace_target(std::move(replacement));
    scene.target_ = replacement_target;
    CHECK_EQ(scene.session->breakpoints().size(), 2U);
    CHECK_EQ(scene.session->breakpoints()[1].address, 0x1008U);
    CHECK_EQ(scene.session->stats().instructions, 0U);
    CHECK(scene.session->run(100).kind == StopKind::Retired);
    CHECK_EQ(scene.target_->pc(), 0x1008U);

    // The debug-info overload re-resolves a line breakpoint against a rebuilt
    // image where line 6 moved.
    krdbg::DebugInfo rebuilt = krdbg::make_fake_debug_info();
    for (krdbg::LineInfo& line : rebuilt.lines) {
        if (line.source == 1U && line.line == 6U) {
            line.address = 0x1020;
        }
    }
    auto rebuilt_target = std::make_unique<FakeTarget>();
    FakeTarget* rebuilt_raw = rebuilt_target.get();
    scene.session->replace_target(
        std::move(rebuilt_target), std::optional<krdbg::DebugInfo>{rebuilt});
    scene.target_ = rebuilt_raw;
    CHECK_EQ(scene.session->breakpoints().size(), 2U);
    CHECK_EQ(scene.session->breakpoints()[1].address, 0x1020U);

    CHECK(scene.restart());
    bool reloaded = false;
    scene.session->set_reload(
        [&reloaded](krdbg::IDebugTarget& target, std::string& error) {
            reloaded = true;
            return target.reset(error);
        });
    CHECK(scene.restart());
    CHECK(reloaded);
    CHECK_EQ(scene.target_->pc(), 0x1000U);
    CHECK_EQ(scene.session->breakpoints().size(), 2U);
}

KRDBG_TEST(session_resolves_register_live_ranges_at_the_pc) {
    FakeTarget* fake = nullptr;
    const std::unique_ptr<DebugSession> session = make_location_session(&fake);
    CHECK(session != nullptr);

    CHECK(fake->set_pc(0x1008));
    const std::array<std::uint8_t, 4> in_range_home{77, 0, 0, 0};
    CHECK(fake->write_memory(0x20FC, in_range_home));
    const std::array<std::uint8_t, 4> outside_home{88, 0, 0, 0};
    CHECK(fake->write_memory(0x20F8, outside_home));
    const std::array<std::uint8_t, 4> unusable_home{99, 0, 0, 0};
    CHECK(fake->write_memory(0x20F4, unusable_home));
    const std::array<std::uint8_t, 8> held_home{7, 0, 0, 0, 8, 0, 0, 0};
    CHECK(fake->write_memory(0x20E0, held_home));
    CHECK(fake->write_value("gpr", 3, krdbg::ScalarValue{11, 32}));
    CHECK(fake->write_value("gpr", 4, krdbg::ScalarValue{12, 32}));
    CHECK(fake->write_value("core", 5,
                            krdbg::ScalarValue{point_bits(3, 4), 64}));

    const std::vector<VariableView> locals = session->locals(0);
    const VariableView* in_range = find_variable(locals, "in_range");
    CHECK(in_range != nullptr);
    // The two ranges overlap at 0x1008; the earliest start wins, so the value
    // comes from R3 and not R4.
    CHECK(in_range != nullptr && in_range->value == "11");
    CHECK(in_range != nullptr &&
          in_range->location.kind == krdbg::LocationKind::Register);
    CHECK(in_range != nullptr && in_range->location.group == "gpr");
    CHECK(in_range != nullptr && in_range->location.index == 3);
    CHECK(in_range != nullptr && in_range->location_text == "register: R3");
    CHECK(in_range != nullptr && !in_range->unavailable);

    const VariableView* outside = find_variable(locals, "outside");
    CHECK(outside != nullptr && outside->value == "88");
    CHECK(outside != nullptr && outside->location.kind ==
                                    krdbg::LocationKind::FrameOffset);
    CHECK(outside != nullptr && outside->location_text.empty());

    const VariableView* unusable = find_variable(locals, "unusable");
    CHECK(unusable != nullptr && unusable->value == "<optimized out>");
    CHECK(unusable != nullptr && unusable->unavailable);

    // The aggregate expands through the resolved register, not its home slot.
    const VariableView* held = find_variable(locals, "held");
    CHECK(held != nullptr && held->has_children);
    if (held != nullptr) {
        const std::vector<krdbg::MemberView> members =
            session->members(*held);
        CHECK_EQ(members.size(), 2U);
        CHECK(members.size() == 2U && members[0].value == "3");
        CHECK(members.size() == 2U && members[1].value == "4");
    }

    // Outside every range the declared home is read again; the unusable slot
    // stays unread even though it contains bytes.
    CHECK(fake->set_pc(0x1030));
    const std::vector<VariableView> home = session->locals(0);
    const VariableView* home_in_range = find_variable(home, "in_range");
    CHECK(home_in_range != nullptr && home_in_range->value == "77");
    CHECK(home_in_range != nullptr && home_in_range->location_text.empty());
    const VariableView* home_unusable = find_variable(home, "unusable");
    CHECK(home_unusable != nullptr &&
          home_unusable->value == "<optimized out>");
    const VariableView* home_held = find_variable(home, "held");
    CHECK(home_held != nullptr);
    if (home_held != nullptr) {
        const std::vector<krdbg::MemberView> members =
            session->members(*home_held);
        CHECK(members.size() == 2U && members[0].value == "7");
        CHECK(members.size() == 2U && members[1].value == "8");
    }

    // A PC inside only the second range reads its register.
    CHECK(fake->set_pc(0x1012));
    const std::vector<VariableView> second = session->locals(0);
    const VariableView* second_range = find_variable(second, "in_range");
    CHECK(second_range != nullptr && second_range->value == "12");
    CHECK(second_range != nullptr && second_range->location.index == 4);
}

KRDBG_TEST(session_register_live_range_in_a_caller_frame_is_unavailable) {
    FakeTarget* fake = nullptr;
    const std::unique_ptr<DebugSession> session = make_location_session(&fake);
    CHECK(session != nullptr);
    CHECK(fake->set_pc(0x1000));
    // Frame 1's pc is inside `main`'s range for `in_range`.
    fake->set_callers({krdbg::RawFrame{0x1004, 0x2100}});
    CHECK(fake->write_value("gpr", 3, krdbg::ScalarValue{11, 32}));
    const std::array<std::uint8_t, 4> in_range_home{77, 0, 0, 0};
    CHECK(fake->write_memory(0x20FC, in_range_home));
    const std::array<std::uint8_t, 4> outside_home{88, 0, 0, 0};
    CHECK(fake->write_memory(0x20F8, outside_home));

    CHECK_EQ(session->call_stack().size(), 2U);
    const std::vector<VariableView> caller = session->locals(1);
    const VariableView* in_range = find_variable(caller, "in_range");
    CHECK(in_range != nullptr);
    // RawFrame carries no register snapshot, so the current R3 must not be
    // reported as the caller's value.
    CHECK(in_range != nullptr && in_range->value == "?");
    CHECK(in_range != nullptr && in_range->unavailable);
    CHECK(in_range != nullptr && in_range->value != "11");

    // A memory-home variable in the caller frame still reads through its slot.
    const VariableView* outside = find_variable(caller, "outside");
    CHECK(outside != nullptr && outside->value == "88");
}

KRDBG_TEST(session_indirect_variable_reads_the_object_through_its_slot) {
    auto target = std::make_unique<FakeTarget>();
    FakeTarget* fake = target.get();
    const auto reload =
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{};
    const DebugSession session(
        std::move(target),
        std::optional<krdbg::DebugInfo>{make_indirect_debug_info()}, reload);

    // The argument slot at frame_base - 8 holds the object's address; the object
    // holds x = 1, y = 2.
    const std::array<std::uint8_t, 4> slot{0x00, 0x20, 0x00, 0x00};
    CHECK(fake->write_memory(0x20F8, slot));
    const std::array<std::uint8_t, 8> object{1, 0, 0, 0, 2, 0, 0, 0};
    CHECK(fake->write_memory(0x2000, object));

    const std::vector<VariableView> locals = session.locals(0);
    const VariableView* v = find_variable(locals, "v");
    CHECK(v != nullptr);
    if (v == nullptr) {
        return;
    }
    CHECK(v->location.kind == krdbg::LocationKind::IndirectFrameOffset);
    CHECK_EQ(v->type_name, std::string("Vec"));
    CHECK_EQ(v->size, 8U);
    CHECK(v->has_children);
    CHECK(!v->unavailable);
    const std::vector<krdbg::MemberView> members = session.members(*v);
    CHECK_EQ(members.size(), 2U);
    if (members.size() == 2U) {
        CHECK_EQ(members[0].name, std::string("x"));
        CHECK_EQ(members[0].value, std::string("1"));
        CHECK_EQ(members[1].name, std::string("y"));
        CHECK_EQ(members[1].value, std::string("2"));
    }
}

KRDBG_TEST(session_indirect_variable_with_a_zero_slot_is_unavailable) {
    auto target = std::make_unique<FakeTarget>();
    const auto reload =
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{};
    const DebugSession session(
        std::move(target),
        std::optional<krdbg::DebugInfo>{make_indirect_debug_info()}, reload);

    // The slot still holds zero: the prologue has not spilled the argument, so
    // the variable has no object to show and address zero must not be read.
    const std::vector<VariableView> locals = session.locals(0);
    const VariableView* v = find_variable(locals, "v");
    CHECK(v != nullptr);
    if (v == nullptr) {
        return;
    }
    CHECK_EQ(v->value, std::string("?"));
    CHECK(v->unavailable);
    CHECK(!v->has_children);
    CHECK(session.members(*v).empty());
}

KRDBG_TEST(session_matches_locals_by_function_symbol_and_shows_display_name) {
    krdbg::DebugInfo info = krdbg::make_fake_debug_info();
    // KR32/KR16 C++ member function: F carries the display name, V/W name the
    // function by its mangled symbol.
    info.functions.push_back(krdbg::FunctionInfo{"Counter::add", "Counter_add",
                                                 0x1024, 0x1034, 2, 9, 0});
    krdbg::VariableInfo by;
    by.function = "Counter_add";
    by.name = "by";
    by.type = 0;
    by.size = 4;
    by.location =
        krdbg::Location{krdbg::LocationKind::FrameOffset, -8, {}, 0, 0};
    by.flags = krdbg::VariableParam;
    info.variables.push_back(by);
    // A duplicate V/W record from another translation unit must not repeat the
    // row.
    info.variables.push_back(by);

    // A kr216-style function: its records use the display name and carry no
    // separate symbol.
    info.functions.push_back(
        krdbg::FunctionInfo{"plain", "", 0x1040, 0x1050, 2, 10, 0});
    krdbg::VariableInfo plain_local;
    plain_local.function = "plain";
    plain_local.name = "x";
    plain_local.type = 0;
    plain_local.size = 4;
    plain_local.location =
        krdbg::Location{krdbg::LocationKind::FrameOffset, -12, {}, 0, 0};
    plain_local.flags = krdbg::VariableLocal;
    info.variables.push_back(plain_local);

    auto target = std::make_unique<FakeTarget>();
    FakeTarget* fake = target.get();
    const auto reload =
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{};
    const DebugSession session(
        std::move(target), std::optional<krdbg::DebugInfo>{std::move(info)},
        reload);

    CHECK(fake->set_pc(0x1024));
    const std::array<std::uint8_t, 4> by_home{5, 0, 0, 0};
    CHECK(fake->write_memory(0x20F8, by_home));

    const std::vector<FrameView> stack = session.call_stack();
    CHECK_EQ(stack.size(), 1U);
    // The call stack shows the source-level name, not the mangled symbol.
    CHECK_EQ(stack[0].function, "Counter::add");

    const std::vector<VariableView> locals = session.locals(0);
    CHECK_EQ(locals.size(), 1U);
    const VariableView* found = find_variable(locals, "by");
    CHECK(found != nullptr && found->value == "5");

    CHECK(fake->set_pc(0x1040));
    const std::array<std::uint8_t, 4> local_home{6, 0, 0, 0};
    CHECK(fake->write_memory(0x20F4, local_home));
    const std::vector<VariableView> plain = session.locals(0);
    const VariableView* plain_x = find_variable(plain, "x");
    CHECK(plain_x != nullptr && plain_x->value == "6");
}
KRDBG_TEST(session_char_pointer_shows_the_ascii_string) {
    krdbg::DebugInfo info;
    info.pointer_bits = 32;

    krdbg::TypeInfo char_type;
    char_type.name = "i8";
    char_type.size = 1;
    char_type.kind = krdbg::TypeKind::Builtin;

    krdbg::TypeInfo pointer_type;
    pointer_type.name = "i8*";
    pointer_type.size = 4;
    pointer_type.kind = krdbg::TypeKind::Pointer;
    pointer_type.element = 0;

    info.types = {char_type, pointer_type};
    info.type_by_name = {{"i8", 0}, {"i8*", 1}};
    info.functions = {
        krdbg::FunctionInfo{"main", "main", 0x1000, 0x1040, 0, 0, 0}};

    krdbg::VariableInfo text;
    text.function = "main";
    text.name = "text";
    text.type = 1;
    text.size = 4;
    text.location = krdbg::Location{krdbg::LocationKind::FrameOffset, -40, {}, 0, 0};
    text.flags = krdbg::VariableLocal;
    info.variables = {text};

    auto target = std::make_unique<FakeTarget>();
    FakeTarget* fake = target.get();
    const auto reload =
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{};
    DebugSession session(std::move(target), std::optional<krdbg::DebugInfo>{info},
                         reload);

    const std::array<std::uint8_t, 4> address{0x00, 0x30, 0x00, 0x00};
    CHECK(fake->write_memory(0x20D8, std::span<const std::uint8_t>(address)));
    const std::string message = "hello, KR32";
    CHECK(fake->write_memory(
        0x3000, std::span<const std::uint8_t>(
                    reinterpret_cast<const std::uint8_t*>(message.data()),
                    message.size())));

    const std::vector<VariableView> locals = session.locals();
    CHECK_EQ(locals.size(), 1U);
    if (!locals.empty()) {
        CHECK_EQ(locals[0].pointer_target, 0x3000U);
        CHECK(locals[0].has_pointer_target);
        CHECK(locals[0].value.find("hello, KR32") != std::string::npos);
    }
}
