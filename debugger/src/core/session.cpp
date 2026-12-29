#include "krdbg/session.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "debug_info_util.h"
#include "variables.h"

namespace krdbg {
namespace {

constexpr std::uint64_t kStepGuard = 1'000'000;
constexpr std::uint64_t kRunGuard = 10'000'000;
constexpr std::size_t kFrameCap = 64;

struct LineKey {
    bool valid = false;
    std::uint32_t source = 0;
    std::uint32_t line = 0;
};

LineKey line_key(const DebugInfo& info, std::uint64_t pc) {
    const LineInfo* line = detail::find_line(info, pc);
    if (line == nullptr) {
        return {};
    }
    return LineKey{true, line->source, line->line};
}

bool same_line(const LineKey& left, const LineKey& right) {
    if (!left.valid || !right.valid) {
        return left.valid == right.valid;
    }
    return left.source == right.source && left.line == right.line;
}

std::string function_name(const DebugInfo& info, std::uint64_t pc) {
    const FunctionInfo* function = detail::find_function(info, pc);
    return function != nullptr ? function->name : std::string{};
}

std::uint64_t bytes_to_uint(std::span<const std::uint8_t> bytes,
                            bool little_endian) {
    std::uint64_t value = 0;
    const std::size_t count = std::min<std::size_t>(bytes.size(), 8);
    for (std::size_t index = 0; index < count; ++index) {
        const std::size_t source =
            little_endian ? index : bytes.size() - 1 - index;
        value |= static_cast<std::uint64_t>(bytes[source]) << (8 * index);
    }
    return value;
}

bool is_aggregate(const TypeInfo* type) {
    return type != nullptr && (type->kind == TypeKind::Struct ||
                               type->kind == TypeKind::Union ||
                               type->kind == TypeKind::Array);
}

std::string aggregate_value(const TypeInfo* type) {
    return type != nullptr && type->kind == TypeKind::Array
               ? "[" + std::to_string(type->element_count) + "]"
               : "{...}";
}

// Expand a stored value (a variable slot, member bytes, array element or
// pointee bytes) to its children. Arrays and pointers are followed here so the
// same tree can be walked recursively: a struct's pointer field shows "*",
// whose children are the pointed-to aggregate's fields.
std::vector<MemberView> expand_stored_members(
    const DebugInfo& info, const IDebugTarget& target, TypeId type_id,
    std::span<const std::uint8_t> storage, bool little_endian) {
    const TypeInfo* type = detail::find_type(info, type_id);
    if (type == nullptr) {
        return {};
    }
    if (type->kind == TypeKind::Array) {
        const TypeInfo* element = detail::find_type(info, type->element);
        const std::size_t element_size = element != nullptr ? element->size : 0;
        if (element_size == 0) {
            return {};
        }
        std::vector<MemberView> result;
        for (std::uint64_t index = 0; index < type->element_count; ++index) {
            const std::size_t offset =
                static_cast<std::size_t>(index) * element_size;
            if (offset > storage.size() ||
                element_size > storage.size() - offset) {
                break;
            }
            MemberView member;
            member.name = "[" + std::to_string(index) + "]";
            member.type = type->element;
            member.type_name = element->name;
            const auto element_bytes =
                storage.subspan(offset, element_size);
            const bool pointer = element->kind == TypeKind::Pointer;
            if (is_aggregate(element) || pointer) {
                member.value =
                    is_aggregate(element)
                        ? aggregate_value(element)
                        : detail::format_scalar(element, element_bytes,
                                                little_endian);
                const TypeInfo* pointee =
                    pointer ? detail::find_type(info, element->element)
                            : nullptr;
                const bool pointer_children =
                    pointer && pointee != nullptr &&
                    (is_aggregate(pointee) ||
                     pointee->kind == TypeKind::Pointer) &&
                    bytes_to_uint(element_bytes, little_endian) != 0;
                if (is_aggregate(element) || pointer_children) {
                    member.has_children = true;
                    member.storage.assign(element_bytes.begin(),
                                          element_bytes.end());
                }
            } else {
                member.value = detail::format_scalar(
                    element, element_bytes, little_endian);
            }
            result.push_back(std::move(member));
        }
        return result;
    }
    if (type->kind == TypeKind::Pointer) {
        const TypeInfo* element = detail::find_type(info, type->element);
        if (element == nullptr || element->size == 0) {
            return {};
        }
        const std::uint64_t address = bytes_to_uint(storage, little_endian);
        std::vector<std::uint8_t> pointed(element->size);
        if (!target.read_memory(address, pointed)) {
            return {};
        }
        MemberView member;
        member.name = "*";
        member.type = type->element;
        member.type_name = element->name;
        if (is_aggregate(element) || element->kind == TypeKind::Pointer) {
            member.value =
                is_aggregate(element)
                    ? aggregate_value(element)
                    : detail::format_scalar(element, pointed, little_endian);
            member.has_children = true;
            member.storage.assign(pointed.begin(), pointed.end());
        } else {
            member.value =
                detail::format_scalar(element, pointed, little_endian);
        }
        return {std::move(member)};
    }
    return detail::expand_members(info, type_id, storage, little_endian);
}

bool same_location(const Location& left, const Location& right) {
    if (left.kind != right.kind) {
        return false;
    }
    switch (left.kind) {
    case LocationKind::None:
        return true;
    case LocationKind::FrameOffset:
    case LocationKind::IndirectFrameOffset:
        return left.frame_offset == right.frame_offset;
    case LocationKind::Register:
        return left.group == right.group && left.index == right.index;
    case LocationKind::Absolute:
        return left.address == right.address;
    }
    return false;
}

} // namespace

struct DebugSession::Impl {
    struct Breakpoint {
        BreakpointId id = kInvalidBreakpoint;
        bool enabled = true;
        bool has_line = false;
        bool resolved = false;
        bool temporary = false;
        // A source line can have several records: cloned C++ functions emit one
        // copy per derived type, and every copy executes the same line. The
        // breakpoint must arm at all of them; `address` is the first for the UI.
        std::vector<std::uint64_t> addresses;
        std::uint64_t address = 0;
        std::string file;
        int line = 0;
    };

    std::unique_ptr<IDebugTarget> target;
    std::optional<DebugInfo> info;
    std::function<bool(IDebugTarget&, std::string&)> reload;
    DebugInfo empty_info;
    std::uint64_t baseline = 0;
    DebugIoLog io_log;
    double run_seconds = 0.0;
    Clock clock;
    std::atomic<bool> pause_requested{false};
    std::vector<Breakpoint> breakpoints;
    BreakpointId next_breakpoint = 1;
    // A user-initiated step/run from a breakpoint stop consumes this one-shot
    // exemption for the current PC. It must not survive the first retired
    // instruction: a branch back to the same address stops normally.
    bool skip_breakpoint_once = false;
    std::uint64_t skip_breakpoint_pc = 0;

    [[nodiscard]] std::chrono::steady_clock::time_point now() const {
        return clock ? clock() : std::chrono::steady_clock::now();
    }

    void accumulate(std::chrono::steady_clock::time_point start) {
        run_seconds += std::chrono::duration<double>(now() - start).count();
    }

    void attach_io_observer() {
        if (target == nullptr) {
            return;
        }
        target->set_io_observer(
            [this](DebugIoChannel channel, std::string_view bytes) {
                if (target == nullptr || bytes.empty()) {
                    return;
                }
                const std::uint64_t raw = target->instructions_executed();
                io_log.append(channel, bytes,
                              raw >= baseline ? raw - baseline : 0, target->pc());
            });
    }

    [[nodiscard]] std::uint64_t depth() const {
        return target != nullptr ? target->unwind().size() : 0;
    }

    void ensure_context() {
        if (target == nullptr) {
            return;
        }
        const std::vector<ContextInfo> contexts = target->contexts();
        const std::uint32_t current = target->current_context();
        for (const ContextInfo& context : contexts) {
            if (context.id == current) {
                return;
            }
        }
        if (!contexts.empty()) {
            target->select_context(contexts.front().id);
        }
    }

    void resolve(Breakpoint& breakpoint) const {
        breakpoint.resolved = false;
        breakpoint.address = 0;
        breakpoint.addresses.clear();
        const DebugInfo& debug = info.has_value() ? *info : empty_info;
        const SourceFile* source = detail::find_source(debug, breakpoint.file);
        if (source == nullptr) {
            return;
        }
        // One location per function: a cloned function repeats the line in each
        // copy, but a single function can also have several line records for one
        // statement. Stopping on the first record of the function is the line
        // breakpoint contract; arming every record would make a step re-trigger
        // the same source line.
        std::vector<const FunctionInfo*> seen_functions;
        bool seen_functionless = false;
        for (const LineInfo& line : debug.lines) {
            if (line.source != source->id ||
                line.line != static_cast<std::uint32_t>(breakpoint.line) ||
                !line.breakable) {
                continue;
            }
            const FunctionInfo* function =
                detail::find_function(debug, line.address);
            if (function == nullptr) {
                if (seen_functionless) continue;
                seen_functionless = true;
            } else {
                if (std::find(seen_functions.begin(), seen_functions.end(),
                              function) != seen_functions.end()) {
                    continue;
                }
                seen_functions.push_back(function);
            }
            breakpoint.addresses.push_back(line.address);
        }
        if (!breakpoint.addresses.empty()) {
            breakpoint.address = breakpoint.addresses.front();
            breakpoint.resolved = true;
        }
    }

    void resolve_line_breakpoints() {
        for (Breakpoint& breakpoint : breakpoints) {
            if (breakpoint.has_line) {
                resolve(breakpoint);
            }
        }
    }

    [[nodiscard]] BreakpointId breakpoint_at(std::uint64_t pc) const {
        if (skip_breakpoint_once && pc == skip_breakpoint_pc) {
            return kInvalidBreakpoint;
        }
        return hit_breakpoint(pc);
    }

    void clear_breakpoint_skip() {
        skip_breakpoint_once = false;
    }

    [[nodiscard]] BreakpointId hit_breakpoint(std::uint64_t pc) const {
        for (const Breakpoint& breakpoint : breakpoints) {
            if (!breakpoint.enabled) {
                continue;
            }
            if (breakpoint.has_line) {
                if (breakpoint.resolved &&
                    std::find(breakpoint.addresses.begin(),
                              breakpoint.addresses.end(),
                              pc) != breakpoint.addresses.end()) {
                    return breakpoint.id;
                }
            } else if (breakpoint.address == pc) {
                return breakpoint.id;
            }
        }
        return kInvalidBreakpoint;
    }

    [[nodiscard]] bool breakpoint_resolved(BreakpointId id) const {
        for (const Breakpoint& breakpoint : breakpoints) {
            if (breakpoint.id == id) {
                return breakpoint.resolved;
            }
        }
        return false;
    }

    BreakpointId add_address(std::uint64_t address, bool temporary);
    BreakpointId add_line(std::string_view file, int line, bool temporary);
    void remove_breakpoint(BreakpointId id);

    // Resolves the variable's location for one frame at one PC. Inside a
    // LocationInfo range the value is that register; a caller frame has no
    // register snapshot, so a range-resolved register is unavailable there.
    // Outside every range the declared home is used, unless the producer marked
    // the slot unusable.
    [[nodiscard]] VariableView make_view(const VariableInfo& variable,
                                         std::uint64_t frame_base,
                                         std::uint64_t pc,
                                         int frame_index) const {
        VariableView view;
        view.name = variable.name;
        view.type = variable.type;
        view.size = variable.size;
        view.location = variable.location;
        view.frame_base = frame_base;
        const DebugInfo& debug = info.has_value() ? *info : empty_info;
        const TypeInfo* type = detail::find_type(debug, variable.type);
        if (type != nullptr) {
            view.type_name = type->name;
            if (view.size == 0) {
                view.size = type->size;
            }
        }
        const LocationInfo* range =
            detail::location_at(debug, variable.function, variable.name, pc);
        if (range != nullptr) {
            view.location = range->location;
        }
        const bool range_register =
            range != nullptr && range->location.kind == LocationKind::Register;
        if (range_register && frame_index > 0) {
            // RawFrame carries only pc and frame_base; the registers hold this
            // frame's live values, not the caller's at call time.
            view.value = "?";
            view.unavailable = true;
            return view;
        }
        if (range == nullptr && (variable.flags & VariableSlotUnusable) != 0U) {
            view.value = "<optimized out>";
            view.unavailable = true;
            return view;
        }
        if (range_register) {
            view.location_text = detail::register_label(view.location);
        }
        std::vector<std::uint8_t> storage;
        const bool readable =
            target != nullptr &&
            detail::read_variable_storage(*target, frame_base, view.location,
                                          view.size, storage);
        std::string char_text;
        bool char_pointer = false;
        if (readable && target != nullptr) {
            std::uint64_t address = 0;
            if (detail::resolve_storage_address(*target, frame_base, view.location,
                                                address)) {
                view.storage_address = address;
                view.has_storage_address = true;
            }
            const bool little_endian =
                target->layout(target->current_context()).little_endian;
            if (type != nullptr && type->kind == TypeKind::Pointer &&
                !storage.empty()) {
                view.pointer_target = bytes_to_uint(storage, little_endian);
                view.has_pointer_target = true;
                const TypeInfo* element = detail::find_type(debug, type->element);
                if (element != nullptr && view.pointer_target != 0 &&
                    (element->kind == TypeKind::Struct ||
                     element->kind == TypeKind::Union ||
                     element->kind == TypeKind::Array ||
                     element->kind == TypeKind::Pointer)) {
                    // A pointer to an aggregate (or to another pointer) is a
                    // tree node: expanding it reads the pointee through the
                    // synthetic "*" member.
                    view.has_children = true;
                }
                if (detail::is_char_like(element)) {
                    char_text = detail::read_c_string(*target, view.pointer_target);
                    char_pointer = true;
                }
            } else if (type != nullptr && type->kind == TypeKind::Array) {
                const TypeInfo* element = detail::find_type(debug, type->element);
                if (detail::is_char_like(element)) {
                    for (const std::uint8_t byte : storage) {
                        if (byte == 0) {
                            break;
                        }
                        char_text.push_back(static_cast<char>(byte));
                    }
                }
            }
        }
        // An indirect location whose slot still holds zero has no object to show.
        // Report that instead of the aggregate placeholder the type would
        // otherwise render, so the surface says "unavailable" rather than "{}".
        if (!readable &&
            view.location.kind == LocationKind::IndirectFrameOffset) {
            view.value = "?";
            view.unavailable = true;
            return view;
        }
        if (type != nullptr && (type->kind == TypeKind::Struct ||
                                type->kind == TypeKind::Union ||
                                type->kind == TypeKind::Array)) {
            view.has_children = true;
            view.value = type->kind == TypeKind::Array
                             ? "[" + std::to_string(type->element_count) + "]"
                             : "{...}";
        } else if (readable) {
            const bool little_endian =
                target->layout(target->current_context()).little_endian;
            view.value = detail::format_scalar(type, storage, little_endian);
            if (char_pointer && !char_text.empty()) {
                view.value += "  \"" + char_text + "\"";
            }
        } else {
            view.value = "?";
        }
        if (!char_text.empty() && type != nullptr && type->kind == TypeKind::Array) {
            view.value += "  \"" + char_text + "\"";
        }
        return view;
    }
};

BreakpointId DebugSession::Impl::add_address(std::uint64_t address,
                                             bool temporary) {
    Breakpoint breakpoint;
    breakpoint.id = next_breakpoint++;
    breakpoint.address = address;
    breakpoint.temporary = temporary;
    breakpoints.push_back(std::move(breakpoint));
    return breakpoints.back().id;
}

BreakpointId DebugSession::Impl::add_line(std::string_view file, int line,
                                          bool temporary) {
    Breakpoint breakpoint;
    breakpoint.id = next_breakpoint++;
    breakpoint.has_line = true;
    breakpoint.temporary = temporary;
    breakpoint.file = std::string(file);
    breakpoint.line = line;
    resolve(breakpoint);
    breakpoints.push_back(std::move(breakpoint));
    return breakpoints.back().id;
}

void DebugSession::Impl::remove_breakpoint(BreakpointId id) {
    breakpoints.erase(std::remove_if(breakpoints.begin(), breakpoints.end(),
                                     [id](const Breakpoint& breakpoint) {
                                         return breakpoint.id == id;
                                     }),
                      breakpoints.end());
}

DebugSession::DebugSession(std::unique_ptr<IDebugTarget> target,
                           std::optional<DebugInfo> info,
                           std::function<bool(IDebugTarget&, std::string&)> reload,
                           Clock clock)
    : impl_(std::make_unique<Impl>()) {
    impl_->target = std::move(target);
    impl_->info = std::move(info);
    impl_->reload = std::move(reload);
    impl_->clock = std::move(clock);
    impl_->baseline =
        impl_->target != nullptr ? impl_->target->instructions_executed() : 0;
    impl_->attach_io_observer();
}

DebugSession::~DebugSession() = default;

bool DebugSession::restart(std::string& error) {
    if (impl_->target == nullptr) {
        error = "no target";
        return false;
    }
    const bool ok = impl_->reload ? impl_->reload(*impl_->target, error)
                                  : impl_->target->reset(error);
    if (!ok) {
        return false;
    }
    error.clear();
    impl_->baseline = impl_->target->instructions_executed();
    impl_->io_log.clear();
    impl_->run_seconds = 0.0;
    impl_->pause_requested = false;
    impl_->resolve_line_breakpoints();
    impl_->ensure_context();
    impl_->attach_io_observer();
    return true;
}

void DebugSession::set_reload(
    std::function<bool(IDebugTarget&, std::string&)> reload) {
    impl_->reload = std::move(reload);
}

void DebugSession::replace_target(std::unique_ptr<IDebugTarget> target) {
    replace_target(std::move(target), impl_->info);
}

void DebugSession::replace_target(std::unique_ptr<IDebugTarget> target,
                                  std::optional<DebugInfo> info) {
    impl_->target = std::move(target);
    impl_->info = std::move(info);
    impl_->baseline =
        impl_->target != nullptr ? impl_->target->instructions_executed() : 0;
    impl_->io_log.clear();
    impl_->run_seconds = 0.0;
    impl_->pause_requested = false;
    impl_->resolve_line_breakpoints();
    impl_->ensure_context();
    impl_->attach_io_observer();
}

std::vector<ContextInfo> DebugSession::contexts() const {
    return impl_->target != nullptr ? impl_->target->contexts()
                                    : std::vector<ContextInfo>{};
}

bool DebugSession::select_context(std::uint32_t id) {
    return impl_->target != nullptr && impl_->target->select_context(id);
}

std::uint32_t DebugSession::selected_context() const {
    return impl_->target != nullptr ? impl_->target->current_context() : 0;
}

const TargetLayout& DebugSession::layout() const {
    return layout(selected_context());
}

const TargetLayout& DebugSession::layout(std::uint32_t context) const {
    if (impl_->target != nullptr) {
        return impl_->target->layout(context);
    }
    static const TargetLayout empty;
    return empty;
}

StopResult DebugSession::run(std::uint64_t budget) {
    if (impl_->target == nullptr) {
        return StopResult{StopKind::Fault, "no target"};
    }
    IDebugTarget& target = *impl_->target;
    if (target.halted()) {
        return StopResult{StopKind::Halted, "target is halted"};
    }
    const auto start = impl_->now();
    impl_->pause_requested = false;
    StopResult result{StopKind::Budget, "instruction budget"};
    for (std::uint64_t executed = 0; executed < budget; ++executed) {
        if (impl_->pause_requested) {
            result = StopResult{StopKind::Interrupted, "paused"};
            break;
        }
        if (impl_->breakpoint_at(target.pc()) != kInvalidBreakpoint) {
            result = StopResult{StopKind::Retired, "breakpoint"};
            break;
        }
        const StopResult step = target.step_instruction();
        impl_->clear_breakpoint_skip();
        if (step.kind != StopKind::Retired) {
            result = step;
            break;
        }
    }
    impl_->accumulate(start);
    return result;
}

void DebugSession::resume_over_current_breakpoint() {
    if (impl_->target == nullptr) {
        return;
    }
    const std::uint64_t pc = impl_->target->pc();
    if (impl_->hit_breakpoint(pc) != kInvalidBreakpoint) {
        impl_->skip_breakpoint_once = true;
        impl_->skip_breakpoint_pc = pc;
    }
}

StopResult DebugSession::step(StepMode mode) {
    if (impl_->target == nullptr) {
        return StopResult{StopKind::Fault, "no target"};
    }
    IDebugTarget& target = *impl_->target;
    if (target.halted()) {
        return StopResult{StopKind::Halted, "target is halted"};
    }
    const auto start = impl_->now();
    impl_->pause_requested = false;
    StopResult result{StopKind::Retired, {}};
    bool hit_breakpoint = false;
    const DebugInfo& info = impl_->info.has_value() ? *impl_->info
                                                    : impl_->empty_info;

    const auto advance = [&]() -> bool {
        if (impl_->pause_requested) {
            result = StopResult{StopKind::Interrupted, "paused"};
            return false;
        }
        result = target.step_instruction();
        impl_->clear_breakpoint_skip();
        if (result.kind != StopKind::Retired) {
            return false;
        }
        if (impl_->breakpoint_at(target.pc()) != kInvalidBreakpoint) {
            result = StopResult{StopKind::Retired, "breakpoint"};
            hit_breakpoint = true;
            return false;
        }
        return true;
    };
    const auto finish_first = [&]() {
        if (result.kind == StopKind::Retired &&
            impl_->breakpoint_at(target.pc()) != kInvalidBreakpoint) {
            result = StopResult{StopKind::Retired, "breakpoint"};
            hit_breakpoint = true;
        }
    };

    // A depth increase is not by itself "a call was entered". kr232 builds its
    // frame in ENTER, the callee's first instruction, so a stop at the
    // function's entry sees the depth rise while the PC is still in the same
    // function. A call is entered when the PC's function changes, or when the
    // same function is entered again at its first instruction (recursion). The
    // depth remains the fallback for payloads without function bounds.
    const std::uint64_t start_pc = target.pc();
    const FunctionInfo* start_function = function_at(start_pc);
    const std::vector<RawFrame> start_frames = target.unwind();
    const std::uint64_t start_depth = start_frames.size();
    bool recursive_call = false;
    bool left_start_pc = false;
    // Functions entered by a call since the stop, outermost first. A callee
    // with its own frame also raises the depth, but a kr232 callee restores FP
    // in LEAVE before RET; remembering the function keeps it a callee until
    // the PC is back in the starting function.
    std::vector<const FunctionInfo*> callees;
    const auto inside_call = [&]() -> bool {
        const std::uint64_t depth = impl_->depth();
        const FunctionInfo* current_function = function_at(target.pc());
        if (target.pc() != start_pc) {
            left_start_pc = true;
        }
        if (start_function == nullptr || current_function == nullptr) {
            return depth > start_depth;
        }
        if (current_function == start_function) {
            callees.clear();
            if (left_start_pc && target.pc() == start_function->begin) {
                // Only a recursive invocation returns to the entry of the
                // function the stop started in (a depth-only target reaches
                // this before its CALL-created frame is visible).
                recursive_call = true;
                return true;
            }
            if (depth > start_depth) {
                // At a stop on the function's entry this is its own ENTER, not
                // a call; in the body only a recursive frame raises the depth.
                return recursive_call;
            }
            return false;
        }
        // A different function: inside a callee until it returns to the
        // starting function, or inside a nested callee until it returns to its
        // parent. A return from the starting function itself lands on the
        // caller's return address (not a function's first instruction) at or
        // below the starting depth, so over/into stop in the caller instead of
        // running through it to the next function change.
        if (!callees.empty() && current_function == callees.back()) {
            return true;
        }
        if (callees.size() >= 2 &&
            current_function == callees[callees.size() - 2]) {
            callees.pop_back();
            return true;
        }
        if (depth > start_depth ||
            target.pc() == current_function->begin) {
            callees.push_back(current_function);
            return true;
        }
        return false;
    };

    // Whether the unwind cannot publish a caller yet. At a stop whose chain has
    // only the synthetic current frame, a pending CALL return address on the
    // published frame base (kr232 publishes SP when no frame pointer exists,
    // before ENTER) that lands inside a known function means a real caller
    // exists even though the link is not built yet.
    const auto has_hidden_caller = [&](const FunctionInfo* function) {
        if (function == nullptr || start_frames.empty()) {
            return false;
        }
        const std::size_t width =
            std::min<std::size_t>((info.pointer_bits + 7) / 8, 8);
        std::vector<std::uint8_t> raw(width);
        if (width == 0 ||
            !target.read_memory(start_frames[0].frame_base, raw)) {
            return false;
        }
        return function_at(bytes_to_uint(
                   raw, target.layout(target.current_context()).little_endian)) !=
               nullptr;
    };

    // Step-out is driven mainly by the debug function bounds. At a callee entry
    // before its frame exists the unwinder reports the caller's frame pointer,
    // so frames[1] is the caller's caller; a leaf without a frame is missing
    // from the chain entirely. The starting frame is left when the PC is back
    // in a function other than the starting one and no frame-less callee is
    // still running. The unwind return address remains a useful exact target
    // for shared epilogues outside every F range and for recursive returns.
    const auto step_out = [&]() {
        const FunctionInfo* function = function_at(target.pc());
        const std::uint64_t planned_return =
            start_frames.size() > 1 ? start_frames[1].pc : 0;
        if (function == nullptr) {
            // No function bounds to compare: keep the unwind-depth behaviour.
            if (start_depth <= 1) {
                result = StopResult{StopKind::Interrupted, "no caller frame"};
                return;
            }
            std::uint64_t guard = 0;
            while (impl_->depth() >= start_depth) {
                if (!advance()) {
                    return;
                }
                if (++guard > kStepGuard) {
                    result = StopResult{StopKind::Budget, "step guard"};
                    return;
                }
            }
            return;
        }
        if (start_depth <= 1 && !has_hidden_caller(function)) {
            result = StopResult{StopKind::Interrupted, "no caller frame"};
            return;
        }
        bool frame_less_callee = false;
        std::uint64_t guard = 0;
        while (true) {
            if (!advance()) {
                return;
            }
            if (++guard > kStepGuard) {
                result = StopResult{StopKind::Budget, "step guard"};
                return;
            }
            if (planned_return != 0 && target.pc() == planned_return) {
                return;
            }
            const std::uint64_t depth = impl_->depth();
            const FunctionInfo* current_function = function_at(target.pc());
            if (current_function == nullptr) {
                // Shared epilogues and linkage stubs can sit outside every
                // function range; the unwind also loses the chain there. Keep
                // running to the known return address printed by the caller
                // instead of treating the depth drop as a return.
                continue;
            }
            if (current_function == start_function) {
                // Still in the function the stop started in. kr232 restores
                // FP in LEAVE before the RET instruction, so the depth falls
                // one instruction before the PC actually leaves the function;
                // do not mistake that for arriving in the caller. A recursive
                // return is caught by the planned return address above.
                frame_less_callee = false;
                continue;
            }
            if (depth < start_depth) {
                return;
            }
            if (frame_less_callee) {
                continue;
            }
            if (target.pc() == current_function->begin) {
                // Entered a callee without a frame of its own (or before its
                // ENTER): skip it until we are back in the starting function.
                frame_less_callee = true;
                continue;
            }
            return;
        }
    };

    switch (mode) {
    case StepMode::Instruction:
        result = target.step_instruction();
        impl_->clear_breakpoint_skip();
        finish_first();
        break;
    case StepMode::InstructionOver: {
        result = target.step_instruction();
        impl_->clear_breakpoint_skip();
        finish_first();
        if (result.kind == StopKind::Retired && !hit_breakpoint && inside_call()) {
            std::uint64_t guard = 0;
            while (inside_call()) {
                if (!advance()) {
                    break;
                }
                if (++guard > kStepGuard) {
                    result = StopResult{StopKind::Budget, "step guard"};
                    break;
                }
            }
        }
        break;
    }
    case StepMode::InstructionOut: {
        step_out();
        break;
    }
    case StepMode::LineIn: {
        const LineKey start_key = line_key(info, target.pc());
        result = target.step_instruction();
        impl_->clear_breakpoint_skip();
        finish_first();
        if (result.kind == StopKind::Retired && !hit_breakpoint &&
            start_key.valid) {
            std::uint64_t guard = 0;
            while (true) {
                const LineKey current = line_key(info, target.pc());
                const bool entered = inside_call();
                if (current.valid &&
                    (entered || !same_line(start_key, current))) {
                    break;
                }
                if (!advance()) {
                    break;
                }
                if (++guard > kStepGuard) {
                    result = StopResult{StopKind::Budget, "step guard"};
                    break;
                }
            }
        }
        break;
    }
    case StepMode::LineOver: {
        const LineKey start_key = line_key(info, target.pc());
        result = target.step_instruction();
        impl_->clear_breakpoint_skip();
        finish_first();
        if (result.kind != StopKind::Retired || hit_breakpoint) {
            break;
        }
        std::uint64_t guard = 0;
        while (true) {
            const LineKey current = line_key(info, target.pc());
            const FunctionInfo* current_function = function_at(target.pc());
            // `find_line` already clamps to the enclosing function; compare the
            // function bounds rather than the line record's function id, which
            // a cloned function or a record without a function can disagree on.
            // A known caller also ends the step even though it is a different
            // function; code outside every function range is skipped instead.
            const bool left_start =
                current.valid &&
                (start_function == nullptr || current_function != nullptr) &&
                !same_line(start_key, current);
            if (!inside_call() && left_start) {
                break;
            }
            if (!advance()) {
                break;
            }
            if (++guard > kStepGuard) {
                result = StopResult{StopKind::Budget, "step guard"};
                break;
            }
        }
        break;
    }
    case StepMode::LineOut: {
        step_out();
        break;
    }
    }
    impl_->accumulate(start);
    return result;
}

StopResult DebugSession::run_to_address(std::uint64_t address) {
    const BreakpointId id = impl_->add_address(address, true);
    const StopResult result = run(kRunGuard);
    impl_->remove_breakpoint(id);
    return result;
}

StopResult DebugSession::run_to_line(std::string_view file, int line) {
    const BreakpointId id = impl_->add_line(file, line, true);
    if (!impl_->breakpoint_resolved(id)) {
        // A source line with no line-table record has nothing to run to. Do not
        // execute the instruction guard only to report a misleading budget
        // stop; leave the machine untouched and say why.
        impl_->remove_breakpoint(id);
        // The UI arms a one-shot skip before run-to; no instruction ran, so the
        // next real step/run must still see the breakpoint at the current PC.
        impl_->clear_breakpoint_skip();
        return StopResult{StopKind::Unresolved,
                          "no executable address for " + std::string(file) +
                              ":" + std::to_string(line)};
    }
    const StopResult result = run(kRunGuard);
    impl_->remove_breakpoint(id);
    return result;
}

bool DebugSession::pause() {
    impl_->pause_requested = true;
    return true;
}

ExecutionStats DebugSession::stats() const {
    ExecutionStats result;
    if (impl_->target != nullptr) {
        const std::uint64_t executed = impl_->target->instructions_executed();
        result.instructions =
            executed >= impl_->baseline ? executed - impl_->baseline : 0;
    }
    result.run_seconds = impl_->run_seconds;
    return result;
}

void DebugSession::reset_stats() {
    impl_->baseline =
        impl_->target != nullptr ? impl_->target->instructions_executed() : 0;
    impl_->run_seconds = 0.0;
}

BreakpointId DebugSession::add_address_breakpoint(std::uint64_t address) {
    return impl_->add_address(address, false);
}

BreakpointId DebugSession::add_line_breakpoint(std::string_view file, int line) {
    return impl_->add_line(file, line, false);
}

void DebugSession::set_breakpoint_enabled(BreakpointId id, bool enabled) {
    for (Impl::Breakpoint& breakpoint : impl_->breakpoints) {
        if (breakpoint.id == id) {
            breakpoint.enabled = enabled;
            return;
        }
    }
}

void DebugSession::remove_breakpoint(BreakpointId id) {
    impl_->remove_breakpoint(id);
}

std::vector<BreakpointView> DebugSession::breakpoints() const {
    std::vector<BreakpointView> result;
    result.reserve(impl_->breakpoints.size());
    for (const Impl::Breakpoint& breakpoint : impl_->breakpoints) {
        BreakpointView view;
        view.id = breakpoint.id;
        view.enabled = breakpoint.enabled;
        view.address = breakpoint.address;
        view.addresses = breakpoint.addresses;
        if (!view.has_line && view.addresses.empty()) {
            view.addresses.push_back(breakpoint.address);
        }
        view.has_line = breakpoint.has_line;
        view.file = breakpoint.file;
        view.line = breakpoint.line;
        result.push_back(std::move(view));
    }
    return result;
}

const DebugInfo& DebugSession::info() const {
    return impl_->info.has_value() ? *impl_->info : impl_->empty_info;
}

std::vector<FrameView> DebugSession::call_stack() const {
    std::vector<FrameView> result;
    if (impl_->target == nullptr) {
        return result;
    }
    const std::vector<RawFrame> frames = impl_->target->unwind();
    const std::size_t count = std::min(frames.size(), kFrameCap);
    result.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        FrameView view;
        view.index = static_cast<int>(index);
        view.pc = frames[index].pc;
        view.frame_base = frames[index].frame_base;
        view.function = function_name(info(), frames[index].pc);
        result.push_back(std::move(view));
    }
    return result;
}

std::vector<VariableView> DebugSession::locals(int frame) const {
    std::vector<VariableView> result;
    if (impl_->target == nullptr || frame < 0) {
        return result;
    }
    const std::vector<RawFrame> frames = impl_->target->unwind();
    if (static_cast<std::size_t>(frame) >= frames.size()) {
        return result;
    }
    const FunctionInfo* function =
        detail::find_function(info(), frames[static_cast<std::size_t>(frame)].pc);
    if (function == nullptr) {
        return result;
    }
    result.reserve(info().variables.size());
    for (const VariableInfo& variable : info().variables) {
        // Variable records name the function by its identity, which is the
        // mangled symbol for KR32/KR16 C++ members while FunctionInfo::name is
        // the display name.
        if (variable.function != function->identity() ||
            (variable.flags & VariableGlobal) != 0U) {
            continue;
        }
        const RawFrame& raw = frames[static_cast<std::size_t>(frame)];
        VariableView view =
            impl_->make_view(variable, raw.frame_base, raw.pc, frame);
        // A producer can emit the same V/W record from more than one
        // translation unit (the linker dedupes symbols, not debug records), which
        // would repeat a row such as `this`. The first identical record wins; a
        // shadowed variable has a different location and is still listed.
        const bool duplicate =
            std::any_of(result.begin(), result.end(),
                        [&view](const VariableView& existing) {
                            return existing.name == view.name &&
                                   existing.type == view.type &&
                                   existing.size == view.size &&
                                   same_location(existing.location, view.location);
                        });
        if (!duplicate) {
            result.push_back(std::move(view));
        }
    }
    return result;
}

std::vector<VariableView> DebugSession::globals() const {
    std::vector<VariableView> result;
    std::vector<RawFrame> frames;
    if (impl_->target != nullptr) {
        frames = impl_->target->unwind();
    }
    const std::uint64_t base = frames.empty() ? 0 : frames.front().frame_base;
    const std::uint64_t pc = frames.empty() ? 0 : frames.front().pc;
    for (const VariableInfo& variable : info().variables) {
        if ((variable.flags & VariableGlobal) == 0U && !variable.function.empty()) {
            continue;
        }
        result.push_back(impl_->make_view(variable, base, pc, 0));
    }
    return result;
}

std::vector<MemberView> DebugSession::members(const MemberView& member) const {
    if (impl_->target == nullptr || member.storage.empty()) {
        return {};
    }
    const bool little_endian =
        impl_->target->layout(impl_->target->current_context()).little_endian;
    return expand_stored_members(info(), *impl_->target, member.type,
                                 member.storage, little_endian);
}

std::vector<MemberView> DebugSession::members(const VariableView& variable) const {
    if (impl_->target == nullptr) {
        return {};
    }
    // Read through the location make_view resolved for this PC: a live-range
    // register expands from the register, a declared home from its frame slot.
    std::vector<std::uint8_t> storage;
    if (!detail::read_variable_storage(*impl_->target, variable.frame_base,
                                       variable.location, variable.size,
                                       storage)) {
        return {};
    }
    const bool little_endian =
        impl_->target->layout(impl_->target->current_context()).little_endian;
    return expand_stored_members(info(), *impl_->target, variable.type, storage,
                                 little_endian);
}

bool DebugSession::read_memory(std::uint64_t address,
                               std::span<std::uint8_t> out) const {
    return impl_->target != nullptr && impl_->target->read_memory(address, out);
}

bool DebugSession::write_memory(std::uint64_t address,
                                std::span<const std::uint8_t> in) {
    return impl_->target != nullptr && impl_->target->write_memory(address, in);
}

std::vector<MemorySpan> DebugSession::memory_usage() const {
    return impl_->target != nullptr ? impl_->target->memory_usage()
                                    : std::vector<MemorySpan>{};
}

StackUsage DebugSession::stack_usage() const {
    return impl_->target != nullptr ? impl_->target->stack_usage()
                                    : StackUsage{};
}

bool DebugSession::read_value(std::string_view group, int index,
                              ScalarValue& value) const {
    return impl_->target != nullptr &&
           impl_->target->read_value(group, index, value);
}

bool DebugSession::write_value(std::string_view group, int index,
                               ScalarValue value) {
    return impl_->target != nullptr &&
           impl_->target->write_value(group, index, value);
}

bool DebugSession::read_flags(std::uint64_t& bits) const {
    return impl_->target != nullptr && impl_->target->read_flags(bits);
}

bool DebugSession::write_flags(std::uint64_t bits) {
    return impl_->target != nullptr && impl_->target->write_flags(bits);
}

bool DebugSession::read_matrix(std::string_view group, int row, int column,
                               float& value) const {
    return impl_->target != nullptr &&
           impl_->target->read_matrix(group, row, column, value);
}

bool DebugSession::write_matrix(std::string_view group, int row, int column,
                                float value) {
    return impl_->target != nullptr &&
           impl_->target->write_matrix(group, row, column, value);
}

bool DebugSession::disassemble(std::uint64_t address,
                               InstructionView& out) const {
    return impl_->target != nullptr && impl_->target->disassemble(address, out);
}

std::uint64_t DebugSession::pc() const {
    return impl_->target != nullptr ? impl_->target->pc() : 0;
}

IComPort* DebugSession::com_port() {
    return impl_->target != nullptr ? impl_->target->com_port() : nullptr;
}

const IVideoSource* DebugSession::video() const {
    return impl_->target != nullptr ? impl_->target->video() : nullptr;
}

ITextDisplay* DebugSession::text_display() {
    return impl_->target != nullptr ? impl_->target->text_display() : nullptr;
}

DebugIoLog& DebugSession::io_log() { return impl_->io_log; }

const DebugIoLog& DebugSession::io_log() const { return impl_->io_log; }

const LineInfo* DebugSession::line_at(std::uint64_t pc) const {
    return detail::find_line(info(), pc);
}

const FunctionInfo* DebugSession::function_at(std::uint64_t pc) const {
    return detail::find_function(info(), pc);
}

const SourceFile* DebugSession::source_for(std::string_view path) const {
    return detail::find_source(info(), path);
}

} // namespace krdbg
