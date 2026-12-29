#include <kr232/machine.h>

#include <krcm/display/display_service.h>
#include <krcm/memory/bulk.h>

#include "host_fs.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <time.h>
#include <unistd.h>
#endif

namespace kr232 {
namespace {

// SYS 64 (ADR 0081): release the host CPU for the guest's millisecond duration.
// Zero returns immediately; POSIX retries a signal-interrupted sleep with the
// time that was left so it never returns before the request elapsed.
void sleep_milliseconds(std::uint32_t milliseconds) {
    if (milliseconds == 0) {
        return;
    }
#if defined(_WIN32)
    ::Sleep(static_cast<DWORD>(milliseconds));
#else
    struct timespec remaining {};
    remaining.tv_sec = static_cast<time_t>(milliseconds / 1000U);
    remaining.tv_nsec = static_cast<long>((milliseconds % 1000U) * 1000000U);
    while (::nanosleep(&remaining, &remaining) != 0 && errno == EINTR) {
    }
#endif
}

// The display service reads and writes guest memory through this view. It is
// deliberately a plain RAM range: the canonical block and the two buffer
// commands never target MMIO, and an address the machine cannot serve becomes
// kStatusBadArgument rather than a fault.
class MachineDisplayMemory final : public krcm::display::DisplayMemory {
public:
    explicit MachineDisplayMemory(Memory& memory) : memory_(memory) {}

    [[nodiscard]] std::uint32_t size() const override { return memory_.ram_bytes(); }

    [[nodiscard]] bool valid_range(std::uint32_t address,
                                   std::uint32_t length) const override {
        return memory_.contains(address, length);
    }

    bool read(std::uint32_t address, std::uint8_t* destination,
              std::uint32_t length) override {
        if (!valid_range(address, length)) {
            return false;
        }
        for (std::uint32_t index = 0; index < length; ++index) {
            if (memory_.read8(address + index, destination[index]) != Access::Ok) {
                return false;
            }
        }
        return true;
    }

    bool write(std::uint32_t address, const std::uint8_t* source,
               std::uint32_t length) override {
        if (!valid_range(address, length)) {
            return false;
        }
        for (std::uint32_t index = 0; index < length; ++index) {
            if (memory_.write8(address + index, source[index]) != Access::Ok) {
                return false;
            }
        }
        return true;
    }

private:
    Memory& memory_;
};

constexpr unsigned kZ = 0;
constexpr unsigned kN = 1;
constexpr unsigned kC = 2;
constexpr unsigned kV = 3;
constexpr unsigned kI = 4;
constexpr unsigned kK = 6;

constexpr std::uint32_t kHardwareFlags = (1u << kI) | (1u << kK);

bool condition_holds(unsigned cond, std::uint32_t flags) {
    const bool z = ((flags >> kZ) & 1u) != 0;
    const bool n = ((flags >> kN) & 1u) != 0;
    const bool c = ((flags >> kC) & 1u) != 0;
    const bool v = ((flags >> kV) & 1u) != 0;
    switch (cond) {
        case 0:
            return z;
        case 1:
            return !z;
        case 2:
            return c;
        case 3:
            return !c;
        case 4:
            return n;
        case 5:
            return !n;
        case 6:
            return v;
        case 7:
            return !v;
        case 8:
            return c && !z;
        case 9:
            return !c || z;
        case 10:
            return n == v;
        case 11:
            return n != v;
        case 12:
            return !z && n == v;
        case 13:
            return z || n != v;
        default:
            return false;
    }
}

int popcount16(std::uint32_t mask) {
    int count = 0;
    for (unsigned bit = 0; bit < 16; ++bit) {
        if ((mask >> bit) & 1u) {
            ++count;
        }
    }
    return count;
}

std::uint64_t double_bits(double value) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

double bits_double(std::uint64_t bits) {
    double value = 0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

// Ops 14-28 of the compact register form: load or store, the operand size, sign
// extension, and the auto-increment step (0 plain, +1 post, -1 pre).
struct CompactMem {
    bool load;
    bool sign;
    unsigned size;
    int step;
};

constexpr CompactMem kCompactMem[15] = {
    {true, false, 4, 0},  {false, false, 4, 0}, {true, false, 1, 0}, {true, true, 1, 0},
    {false, false, 1, 0}, {true, false, 4, 1},  {false, false, 4, 1}, {true, false, 1, 1},
    {true, true, 1, 1},   {false, false, 1, 1}, {true, false, 4, -1}, {false, false, 4, -1},
    {true, false, 1, -1}, {true, true, 1, -1},  {false, false, 1, -1},
};

}  // namespace

Machine::Machine(std::uint32_t ram_bytes, FileSystemOptions files)
    : memory_(ram_bytes),
      files_(std::make_shared<HostFileSystem>(HostFileSystem::Options{
          files.root, files.read_only, files.quota})),
      instruction_cache_(kInstructionCacheEntries) {
    devices_.set_block_handler(
        [this](std::uint32_t command, std::uint32_t a, std::uint32_t b,
               std::uint32_t c) { return block_command(command, a, b, c); });
    reset();
}

void Machine::reset() {
    if (files_) {
        files_->reset();
    }
    std::fill(std::begin(regs_), std::end(regs_), 0u);
    std::fill(std::begin(f_), std::end(f_), 0.0);
    clear_instruction_cache();
    regs_[kZero] = 0;
    regs_[kOne] = 1;
    regs_[kSp] = kResetSp;
    regs_[kFlags] = 1u << kK;
    cycles_ = 0;
    halted_ = false;
    exit_status_ = 0;
    // An unloaded machine starts at the vector table; a failed read leaves this
    // default in place because read32 writes its result only when it succeeds.
    std::uint32_t entry = kResetWord + 4;
    (void)memory_.read32(kResetWord, entry);
    regs_[kPc] = entry;
    (void)memory_.write32(kTrapFrameCell, 0);
}

void Machine::clear_instruction_cache() noexcept {
    for (InstructionCacheEntry& entry : instruction_cache_) {
        entry.valid = false;
    }
}

void Machine::set_reg(unsigned index, std::uint32_t value) noexcept {
    // R0 and R1 are part of the machine model, not storage: a write to either is
    // discarded and a read yields the constant (ISA 2.1). Keeping them out of the
    // array as well as out of `reg` means an instruction cannot observe a stale
    // value through any other path.
    if ((index & 0xFu) == kZero || (index & 0xFu) == kOne) {
        return;
    }
    if ((index & 0xFu) == kFlags) {
        value = (value & ~kHardwareFlags) | (regs_[kFlags] & kHardwareFlags);
    }
    regs_[index & 0xFu] = value;
}

void Machine::set_freg(unsigned index, double value) noexcept { f_[index & 0x3u] = value; }

void Machine::set_flag(unsigned bit, bool value) noexcept {
    if (value) {
        regs_[kFlags] |= (1u << bit);
    } else {
        regs_[kFlags] &= ~(1u << bit);
    }
}

void Machine::set_nz(std::uint32_t value) noexcept {
    set_flag(kZ, value == 0);
    set_flag(kN, (value & 0x80000000u) != 0);
}

unsigned Machine::fetch(std::uint8_t* out, std::uint32_t address) const {
    return memory_.fetch(address, out, 8);
}

StepResult Machine::enter_trap(unsigned vector) {
    // ISA §11.3. The frame records the flags as they were, so IRET can restore K
    // and I; a trap taken with K = 0 lands on the kernel stack, never the user's.
    // The frame pointer is a fixed kernel word, so R12 is an ordinary register,
    // saved in the frame for IRET.
    const std::uint32_t saved_sp = regs_[kSp];
    std::uint32_t previous_frame = 0;
    if (memory_.read32(kTrapFrameCell, previous_frame) != Access::Ok) {
        halted_ = true;
        return StepResult{Stop::Halted, 0, 0, false};
    }
    if (!kernel_mode()) {
        regs_[kSp] = kResetSp;
    }
    regs_[kSp] -= kTrapFrameBytes;
    if (memory_.write32(regs_[kSp], previous_frame) != Access::Ok ||
        memory_.write32(regs_[kSp] + 4, regs_[kR12]) != Access::Ok ||
        memory_.write32(regs_[kSp] + 8, regs_[kPc]) != Access::Ok ||
        memory_.write32(regs_[kSp] + 12, regs_[kFlags]) != Access::Ok ||
        memory_.write32(regs_[kSp] + 16, saved_sp) != Access::Ok ||
        memory_.write32(regs_[kSp] + 20, 0) != Access::Ok ||
        memory_.write32(kTrapFrameCell, regs_[kSp]) != Access::Ok) {
        halted_ = true;
        return StepResult{Stop::Halted, 0, 0, false};
    }
    set_flag(kK, true);
    set_flag(kI, false);
    std::uint32_t handler = 0;
    if (memory_.read32(kResetWord + 4 * vector, handler) != Access::Ok) {
        halted_ = true;
        return StepResult{Stop::Halted, 0, 0, false};
    }
    regs_[kPc] = handler;
    StepResult result;
    // A vector whose handler word is zero is unhandled: there is nothing to run,
    // so the trap is the stop. A vector with a handler continues into it, because
    // that is what a kernel is for; the result still reports the vector so a
    // caller that wants to log traps can see it.
    result.stop = handler == 0 ? Stop::Trapped : Stop::Retired;
    result.vector = vector;
    result.jumped = true;
    return result;
}

StepResult Machine::access_trap() {
    const unsigned vector = access_vector_ != 0 ? access_vector_ : 4;
    access_vector_ = 0;
    return enter_trap(vector);
}

void Machine::record_fault(std::uint32_t pc, std::uint32_t address, unsigned width, bool write,
                           bool fetch) {
    fault_.valid = true;
    fault_.pc = pc;
    fault_.address = address;
    fault_.width = width;
    fault_.write = write;
    fault_.fetch = fetch;
}

StepResult Machine::step() {
    if (halted_) {
        return StepResult{Stop::Halted, 0, exit_status_, false};
    }
    std::uint8_t bytes[8] = {};
    if (!kernel_mode() && (regs_[kPc] < 0x08000000u || regs_[kPc] >= 0xFC000000u)) {
        return enter_trap(8);  // a user-mode fetch outside user RAM
    }
    InstructionCacheEntry& cache_entry =
        instruction_cache_[(regs_[kPc] >> 1) & (kInstructionCacheEntries - 1)];
    const unsigned available = fetch(bytes, regs_[kPc]);
    if (available == 0) {
        record_fault(regs_[kPc], regs_[kPc], 1, false, true);
        return access_trap();
    }
    const bool cache_hit =
        cache_entry.valid && cache_entry.pc == regs_[kPc] &&
        cache_entry.count == available &&
        std::memcmp(cache_entry.bytes, bytes, available) == 0;
    if (!cache_hit) {
        cache_entry.decoded = decode(std::span<const std::uint8_t>(bytes, available));
        cache_entry.pc = regs_[kPc];
        cache_entry.count = available;
        std::memcpy(cache_entry.bytes, bytes, available);
        cache_entry.valid = cache_entry.decoded.ok;
    }
    const Decoded& decoded = cache_entry.decoded;
    if (!decoded.ok) {
        return enter_trap(2);
    }
    const StepResult result = execute(decoded);
    if (result.stop == Stop::Retired) {
        if (!result.jumped) {
            regs_[kPc] += decoded.length;
        }
        ++cycles_;
        devices_.tick(cycles_);
        if (devices_.graphics_pending()) {
            devices_.run_graphics(memory_);
        }
        if (devices_.blitter_pending()) {
            devices_.run_blitter(memory_);
        }
        if (devices_.reset_requested()) {
            devices_.clear_requests();
            reset();
        } else if (devices_.halt_requested()) {
            devices_.clear_requests();
            halted_ = true;
            exit_status_ = 0;
        }
    }
    return result;
}

StepResult Machine::execute(const Decoded& d) {
    const StepResult retired{};

    const auto nz = [this](std::uint32_t value) { set_nz(value); };
    const auto logic = [&nz, this](std::uint32_t value) {
        nz(value);
        set_flag(kC, false);
        set_flag(kV, false);
        return value;
    };
    const auto add = [&nz, this](std::uint32_t a, std::uint32_t b, std::uint32_t cin) {
        const std::uint64_t sum = static_cast<std::uint64_t>(a) + b + cin;
        const auto r = static_cast<std::uint32_t>(sum);
        nz(r);
        set_flag(kC, (sum >> 32) != 0);
        set_flag(kV, ((~(a ^ b) & (a ^ r)) >> 31) != 0);
        return r;
    };
    const auto sub = [&nz, this](std::uint32_t a, std::uint32_t b, std::uint32_t bin) {
        const std::uint64_t wide_b = static_cast<std::uint64_t>(b) + bin;
        const auto r = static_cast<std::uint32_t>(static_cast<std::uint64_t>(a) - wide_b);
        nz(r);
        set_flag(kC, static_cast<std::uint64_t>(a) >= wide_b);
        set_flag(kV, (((a ^ b) & (a ^ r)) >> 31) != 0);
        return r;
    };
    const auto shift = [&nz, this](unsigned op, std::uint32_t a, std::uint32_t count) {
        const unsigned n = count & 0x1Fu;
        if (n == 0) {
            set_flag(kC, false);
            set_flag(kV, false);
            nz(a);
            return a;
        }
        std::uint32_t r = 0;
        switch (op) {
            case 11:  // SHL
                r = a << n;
                set_flag(kC, ((a >> (32 - n)) & 1u) != 0);
                break;
            case 12:  // SHR
                r = a >> n;
                set_flag(kC, ((a >> (n - 1)) & 1u) != 0);
                break;
            default:  // SAR
                r = static_cast<std::uint32_t>(static_cast<std::int32_t>(a) >> n);
                set_flag(kC, ((a >> (n - 1)) & 1u) != 0);
                break;
        }
        set_flag(kV, false);
        nz(r);
        return r;
    };

    const auto load_raw = [this](unsigned size, std::uint32_t address, std::uint32_t& out) {
        access_vector_ = 4;  // an allowed access that fails is an address error
        if (!kernel_mode() &&
            (address < 0x08000000u || address >= 0xFC000000u || address + size > 0xFC000000u)) {
            access_vector_ = 8;  // protection is checked before the address (§11.2)
            return false;
        }
        if (Devices::in_aperture(address)) {
            std::uint32_t word = 0;
            if (!devices_.aperture_read(address, size, word)) {
                return false;  // past 32 MiB: an address error
            }
            out = word;
            return true;
        }
        if (Devices::contains(address)) {
            std::uint32_t word = 0;
            if (devices_.read(address, size, word) != DeviceResult::Ok) {
                return false;  // an undefined offset or a bad shape is an address error
            }
            out = word;
            return true;
        }
        switch (size) {
            case 1: {
                std::uint8_t v = 0;
                if (memory_.read8(address, v) != Access::Ok) {
                    return false;
                }
                out = v;
                return true;
            }            case 2: {
                std::uint16_t v = 0;
                if (memory_.read16(address, v) != Access::Ok) {
                    return false;
                }
                out = v;
                return true;
            }
            default: {
                std::uint32_t v = 0;
                if (memory_.read32(address, v) != Access::Ok) {
                    return false;
                }
                out = v;
                return true;
            }
        }
    };
    const auto store_raw = [this](unsigned size, std::uint32_t address, std::uint32_t value) {
        access_vector_ = 4;
        if (!kernel_mode() &&
            (address < 0x08000000u || address >= 0xFC000000u || address + size > 0xFC000000u)) {
            access_vector_ = 8;
            return false;
        }
        if (Devices::in_aperture(address)) {
            return devices_.aperture_write(address, size, value);
        }
        if (Devices::contains(address)) {
            return devices_.write(address, size, value) == DeviceResult::Ok;
        }
        switch (size) {
            case 1:
                return memory_.write8(address, static_cast<std::uint8_t>(value)) == Access::Ok;
            case 2:
                return memory_.write16(address, static_cast<std::uint16_t>(value)) == Access::Ok;
            default:
                return memory_.write32(address, value) == Access::Ok;
        }
    };
    // A failed access is the only thing a trap report needs from the executor, so
    // record it here, where every path that can fail passes, and clear it on
    // success: a machine that is still running has no fault to report.
    const auto load = [this, &load_raw](unsigned size, std::uint32_t address,
                                        std::uint32_t& out) {
        const bool ok = load_raw(size, address, out);
        if (ok) {
            fault_.valid = false;
        } else {
            record_fault(regs_[kPc], address, size, false, false);
        }
        return ok;
    };
    const auto store = [this, &store_raw](unsigned size, std::uint32_t address,
                                          std::uint32_t value) {
        const bool ok = store_raw(size, address, value);
        if (ok) {
            fault_.valid = false;
        } else {
            record_fault(regs_[kPc], address, size, true, false);
        }
        return ok;
    };
    const auto push = [this, &store](std::uint32_t value) {
        regs_[kSp] -= 4;
        return store(4, regs_[kSp], value);
    };
    const auto pop = [this, &load](std::uint32_t& value) {
        if (!load(4, regs_[kSp], value)) {
            return false;
        }
        regs_[kSp] += 4;
        return true;
    };

    switch (d.kind) {
        case OpClass::Short: {
            // EI, DI, HALT, SYS and IRET are kernel mode only (ISA §11.1);
            // SYSCALL at 0x79 is how user mode enters the kernel.
            if (d.opcode >= 0x73 && d.opcode <= 0x77 && !kernel_mode()) {
                return enter_trap(8);
            }
            const unsigned index = d.opcode & 0xFu;
            if (d.opcode <= 0x0F) {
                if (!push(regs_[index])) {
                    return access_trap();
                }
                return retired;
            }
            if (d.opcode <= 0x1F) {
                std::uint32_t value = 0;
                if (!pop(value)) {
                    return access_trap();
                }
                set_reg(index, value);
                return retired;
            }
            if (d.opcode <= 0x2F) {
                const std::uint32_t value = regs_[index] + 1;
                set_reg(index, value);
                nz(value);
                return retired;
            }
            if (d.opcode <= 0x3F) {
                const std::uint32_t value = regs_[index] - 1;
                set_reg(index, value);
                nz(value);
                return retired;
            }
            if (d.opcode <= 0x4F) {
                if (!push(regs_[kPc] + 1)) {
                    return access_trap();
                }
                set_pc(regs_[index]);
                return StepResult{Stop::Retired, 0, 0, true};
            }
            switch (d.opcode) {
                case 0x70: {  // RET
                    std::uint32_t target = 0;
                    if (!pop(target)) {
                        return access_trap();
                    }
                    set_pc(target);
                    return StepResult{Stop::Retired, 0, 0, true};
                }
                case 0x71:  // NOP
                    return retired;
                case 0x72:  // BRK
                    return enter_trap(1);
                case 0x73: {  // SYS
                    // ISA §13: R7 selects the call, R2-R5 carry the arguments and
                    // R2 returns the result. A refused call answers -1 in R2 and
                    // the program continues; only `exit` stops the machine.
                    //
                    // Descriptors name the display's standard streams: 1 is standard
                    // output (the terminal page) and 0 standard input (the host line
                    // editor and key queue). The console page is the debug serial
                    // stream and stdio does not touch it.
                    constexpr std::uint32_t kRefused = 0xFFFFFFFFu;
                    constexpr std::uint32_t kDisplayOut =
                        Devices::kBase + 8u * Devices::kPageSize;
                    switch (regs_[7]) {
                        case 0: {
                            halted_ = true;
                            exit_status_ = regs_[2];
                            return StepResult{Stop::Halted, 0, exit_status_, false};
                        }
                        case 1: {  // write: R2 fd, R3 address, R4 length
                            const std::uint32_t stream = regs_[2];
                            if (stream != 1u && stream != 2u) {
                                regs_[2] = kRefused;
                                return retired;
                            }
                            const std::uint32_t address = regs_[3];
                            const std::uint32_t length = regs_[4];
                            std::uint32_t written = 0;
                            while (written < length) {
                                std::uint8_t byte = 0;
                                if (memory_.read8(address + written, byte) != Access::Ok) {
                                    break;
                                }
                                std::uint32_t word = byte;
                                if (devices_.write(kDisplayOut, 4, word) !=
                                    DeviceResult::Ok) {
                                    break;
                                }
                                if (stdio_sink_) {
                                    stdio_sink_(static_cast<int>(stream),
                                                static_cast<char>(byte));
                                }
                                ++written;
                            }
                            regs_[2] = written == length ? written : kRefused;
                            return retired;
                        }
                        case 2: {  // read: R2 fd, R3 address, R4 length
                            if (regs_[2] != 0u) {
                                regs_[2] = kRefused;
                                return retired;
                            }
                            const std::uint32_t address = regs_[3];
                            const std::uint32_t length = regs_[4];
                            std::uint32_t got = 0;
                            bool not_ready = false;
                            while (got < length) {
                                std::uint8_t byte = 0;
                                const Devices::InputState state =
                                    devices_.terminal_read_byte(byte);
                                if (state == Devices::InputState::Byte) {
                                    if (memory_.write8(address + got, byte) != Access::Ok) {
                                        break;
                                    }
                                    ++got;
                                } else if (state == Devices::InputState::EndOfInput) {
                                    break;  // 0 bytes is end of input (ISA §13)
                                } else {
                                    // The source is open and nothing is typed yet. A
                                    // request that got no byte answers -1 so a caller
                                    // can retry instead of mistaking it for the end.
                                    not_ready = got == 0u;
                                    break;
                                }
                            }
                            regs_[2] = not_ready ? kRefused : got;
                            return retired;
                        }
                        case 3: {  // time: R2:R3, seconds since the epoch
                            const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
                                std::chrono::system_clock::now().time_since_epoch())
                                                     .count();
                            const auto wide = static_cast<std::uint64_t>(seconds);
                            regs_[2] = static_cast<std::uint32_t>(wide & 0xFFFFFFFFu);
                            regs_[3] = static_cast<std::uint32_t>(wide >> 32);
                            return retired;
                        }
                        case 4: {  // debug_write: R2 address, R3 length
                            const std::uint32_t address = regs_[2];
                            const std::uint32_t length = regs_[3];
                            std::uint32_t written = 0;
                            while (written < length) {
                                std::uint8_t byte = 0;
                                if (memory_.read8(address + written, byte) != Access::Ok) {
                                    break;
                                }
                                std::fputc(byte, stderr);
                                ++written;
                            }
                            std::fflush(stderr);
                            regs_[2] = written == length ? 0u : kRefused;
                            return retired;
                        }
                        case 5: {  // display: the common krc-display command block
                            const auto command =
                                static_cast<krcm::display::Command>(regs_[2]);
                            const std::uint32_t address = regs_[3];
                            const std::uint32_t length = regs_[4];
                            const std::uint32_t words =
                                krcm::display::DisplayService::required_words(command);
                            if (words > krcm::display::kCanonicalWords) {
                                regs_[2] = static_cast<std::uint32_t>(
                                    krcm::display::kStatusBadArgument);
                                return retired;
                            }
                            if (words > 0u) {
                                if (length != words * 4u ||
                                    !memory_.contains(address, length)) {
                                    regs_[2] = static_cast<std::uint32_t>(
                                        krcm::display::kStatusBadArgument);
                                    return retired;
                                }
                            }
                            // No-block commands ignore the block registers: a
                            // caller that leaves a stale R3/R4 still gets the
                            // command's ordinary answer (display-abi §3).
                            std::uint32_t block[krcm::display::kCanonicalWords] = {};
                            for (std::uint32_t word_index = 0; word_index < words;
                                 ++word_index) {
                                if (memory_.read32(address + word_index * 4u,
                                                   block[word_index]) != Access::Ok) {
                                    regs_[2] = static_cast<std::uint32_t>(
                                        krcm::display::kStatusBadArgument);
                                    return retired;
                                }
                            }
                            // A host input source gets a chance to queue a line/key
                            // before READ_LINE/GET_KEY run; the callback guards itself.
                            if (command == krcm::display::Command::ReadLine ||
                                command == krcm::display::Command::ReadLinePrefill ||
                                command == krcm::display::Command::GetKey) {
                                devices_.poll_terminal_input();
                            }
                            MachineDisplayMemory guest_memory(memory_);
                            const std::int32_t status = krcm::display::DisplayService::execute(
                                devices_.display(), guest_memory, command, block, words);
                            if (status == krcm::display::kStatusOk || words > 0u) {
                                for (std::uint32_t word_index = 0; word_index < words;
                                     ++word_index) {
                                    if (memory_.write32(address + word_index * 4u,
                                                        block[word_index]) != Access::Ok) {
                                        regs_[2] = static_cast<std::uint32_t>(
                                            krcm::display::kStatusBadArgument);
                                        return retired;
                                    }
                                }
                            }
                            regs_[2] = static_cast<std::uint32_t>(status);
                            return retired;
                        }
                        case 6: {  // memory: the family SYS 6 hypercall (krcm/docs/memory-abi.md)
                            // The block is six 32-bit words and the call carries its exact
                            // byte length; another shape is rejected rather than half-read.
                            // Every check runs before the host helper, so a malformed
                            // request leaves guest memory untouched.
                            constexpr std::uint32_t kMemoryBlockBytes = 24;
                            constexpr std::uint32_t kMemoryWords = 6;
                            const std::uint32_t block = regs_[2];
                            const std::uint32_t length = regs_[3];
                            if (length != kMemoryBlockBytes ||
                                !memory_.contains(block, kMemoryBlockBytes)) {
                                regs_[2] = kRefused;
                                return retired;
                            }
                            std::uint32_t words[kMemoryWords] = {};
                            for (std::uint32_t word_index = 0; word_index < kMemoryWords;
                                 ++word_index) {
                                if (memory_.read32(block + word_index * 4u,
                                                   words[word_index]) != Access::Ok) {
                                    regs_[2] = kRefused;
                                    return retired;
                                }
                            }
                            const auto operation =
                                static_cast<krcm::memory::Operation>(words[0]);
                            const std::uint32_t destination = words[1];
                            const std::uint32_t source = words[2];
                            const std::uint32_t count = words[3];
                            const std::uint32_t value = words[4];
                            const std::uint32_t element_size = words[5];
                            const bool fill = operation == krcm::memory::Operation::Fill;
                            // Copy and move ignore the fill unit; a fill's unit must be
                            // one the host can repeat.
                            if (!krcm::memory::valid_operation(operation) ||
                                (fill && !krcm::memory::valid_element_size(element_size))) {
                                regs_[2] = kRefused;
                                return retired;
                            }
                            // A zero count touches nothing, so an arbitrary address is
                            // acceptable then, matching the guest kernel's range rule.
                            const auto range_ok = [this](std::uint32_t base,
                                                         std::uint32_t bytes) {
                                return bytes == 0 || memory_.contains(base, bytes);
                            };
                            if (!range_ok(destination, count) ||
                                (!fill && !range_ok(source, count))) {
                                regs_[2] = kRefused;
                                return retired;
                            }
                            // Both ranges are inside RAM; the aperture, device window and
                            // unbacked rows were refused above, so the flat buffer is safe.
                            if (count != 0) {
                                auto* destination_bytes = memory_.host_bytes(destination);
                                if (fill) {
                                    krcm::memory::fill_bytes(destination_bytes, value, count,
                                                             element_size);
                                } else {
                                    krcm::memory::copy_bytes(
                                        destination_bytes, memory_.host_bytes(source), count);
                                }
                            }
                            regs_[2] = count;
                            return retired;
                        }
                        case 64: {  // sleep: R2 = milliseconds; R2 = 0
                            // The host releases the CPU for the duration; the
                            // guest retires no instructions while it waits, and
                            // 0 returns immediately. User mode reaches this
                            // through the kernel's SYS 64 forwarding.
                            if (sleep_handler_) {
                                sleep_handler_(regs_[2]);
                            } else {
                                sleep_milliseconds(regs_[2]);
                            }
                            regs_[2] = 0;
                            return retired;
                        }
                        case 35:  // open(path R2, flags R3)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(5, regs_[2], regs_[3], 0));
                            return retired;
                        case 36:  // close(fd R2)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(4, regs_[2], 0, 0));
                            return retired;
                        case 37:  // read(fd R2, buffer R3, count R4)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(1, regs_[2], regs_[3], regs_[4]));
                            return retired;
                        case 38:  // write(fd R2, buffer R3, count R4)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(2, regs_[2], regs_[3], regs_[4]));
                            return retired;
                        case 39:  // seek(fd R2, offset R3, whence R4)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(3, regs_[2], regs_[3], regs_[4]));
                            return retired;
                        case 52:  // unlink(path R2)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(6, regs_[2], 0, 0));
                            return retired;
                        case 53:  // rename(from R2, to R3)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(7, regs_[2], regs_[3], 0));
                            return retired;
                        case 54:  // stat(path R2, buffer R3, capacity R4)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(8, regs_[2], regs_[3], regs_[4]));
                            return retired;
                        case 55:  // truncate(path R2, length R3)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(9, regs_[2], regs_[3], 0));
                            return retired;
                        case 56:  // getcwd(buffer R2, capacity R3)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(10, regs_[2], regs_[3], 0));
                            return retired;
                        case 57:  // chdir(path R2)
                            regs_[2] = static_cast<std::uint32_t>(
                                block_command(11, regs_[2], 0, 0));
                            return retired;
                        default:
                            return enter_trap(3);
                    }
                }
                case 0x74:
                    set_flag(kI, true);
                    return retired;
                case 0x75:
                    set_flag(kI, false);
                    return retired;
                case 0x76:
                    halted_ = true;
                    return StepResult{Stop::Halted, 0, 0, false};
                case 0x77: {  // IRET
                    std::uint32_t frame = 0;
                    std::uint32_t previous_frame = 0;
                    std::uint32_t frame_r12 = 0;
                    std::uint32_t frame_pc = 0;
                    std::uint32_t frame_flags = 0;
                    std::uint32_t frame_sp = 0;
                    if (memory_.read32(kTrapFrameCell, frame) != Access::Ok ||
                        frame == 0 ||
                        memory_.read32(frame, previous_frame) != Access::Ok ||
                        memory_.read32(frame + 4, frame_r12) != Access::Ok ||
                        memory_.read32(frame + 8, frame_pc) != Access::Ok ||
                        memory_.read32(frame + 12, frame_flags) != Access::Ok ||
                        memory_.read32(frame + 16, frame_sp) != Access::Ok ||
                        memory_.write32(kTrapFrameCell, previous_frame) != Access::Ok) {
                        return access_trap();
                    }
                    regs_[kR12] = frame_r12;
                    regs_[kPc] = frame_pc;
                    regs_[kFlags] = frame_flags;
                    regs_[kSp] = frame_sp;
                    return StepResult{Stop::Retired, 0, 0, true};
                }
                case 0x78:
                    set_reg(2, static_cast<std::uint32_t>(cycles_ & 0xFFFFFFFFu));
                    return retired;
                case 0x79:  // SYSCALL: the saved PC is the next instruction
                    regs_[kPc] += d.length;
                    return enter_trap(9);
                default:
                    return enter_trap(2);
            }
        }
        case OpClass::Register: {
            const unsigned top = d.opcode & 0xF0u;
            if (top == 0x50) {
                set_reg(d.a, static_cast<std::uint32_t>(d.immediate));
                return retired;
            }
            if (top == 0x60) {
                std::uint32_t value = 0;
                if (!load(4, d.address, value)) {
                    return access_trap();
                }
                set_reg(d.a, value);
                return retired;
            }
            if (!store(4, d.address, regs_[d.a])) {
                return access_trap();
            }
            return retired;
        }
        case OpClass::Compact: {
            const unsigned a = d.a;
            const unsigned b = d.b;
            if (d.op == 0) {
                set_reg(a, regs_[b]);
                return retired;
            }
            if (d.op >= 1 && d.op <= 8) {
                const std::uint32_t left = regs_[a];
                const std::uint32_t right = regs_[b];
                switch (d.op) {
                    case 1:
                        set_reg(a, add(left, right, 0));
                        break;
                    case 2:
                        set_reg(a, add(left, right, flag(kC) ? 1u : 0u));
                        break;
                    case 3:
                        set_reg(a, sub(left, right, 0));
                        break;
                    case 4:
                        set_reg(a, sub(left, right, flag(kC) ? 1u : 0u));
                        break;
                    case 5:
                        set_reg(a, logic(left & right));
                        break;
                    case 6:
                        set_reg(a, logic(left | right));
                        break;
                    case 7:
                        set_reg(a, logic(left ^ right));
                        break;
                    default:
                        sub(left, right, 0);
                        break;
                }
                return retired;
            }
            if (d.op >= 9 && d.op <= 13) {
                const std::uint32_t left = regs_[a];
                const std::uint32_t right = regs_[b];
                switch (d.op) {
                    case 9: {
                        const std::uint32_t r = left * right;
                        set_reg(a, r);
                        nz(r);
                        break;
                    }
                    case 10: {
                        const std::uint64_t r = static_cast<std::uint64_t>(left) * right;
                        set_reg(a, static_cast<std::uint32_t>(r >> 32));
                        nz(static_cast<std::uint32_t>(r >> 32));
                        break;
                    }
                    default:
                        set_reg(a, shift(d.op, left, right));
                        break;
                }
                return retired;
            }
            if (d.op >= 14 && d.op <= 28) {
                const CompactMem& spec = kCompactMem[d.op - 14];
                std::uint32_t address = regs_[b];
                if (spec.step < 0) {
                    address -= spec.size;
                }
                std::uint32_t value = 0;
                if (spec.load) {
                    if (!load(spec.size, address, value)) {
                        return access_trap();
                    }
                    if (spec.sign) {
                        if (spec.size == 1) {
                            value = static_cast<std::uint32_t>(static_cast<std::int32_t>(
                                static_cast<std::int8_t>(value & 0xFFu)));
                        }
                    }
                    set_reg(a, value);
                } else {
                    if (!store(spec.size, address, regs_[a])) {
                        return access_trap();
                    }
                }
                if (spec.step != 0) {
                    set_reg(b, address + spec.size);
                }
                return retired;
            }
            switch (d.op) {
                case 29: {  // NEG
                    const std::uint32_t r = sub(0, regs_[a], 0);
                    set_reg(a, r);
                    return retired;
                }
                case 30: {  // NOT
                    const std::uint32_t r = ~regs_[a];
                    set_reg(a, r);
                    nz(r);
                    set_flag(kC, false);
                    set_flag(kV, false);
                    return retired;
                }
                default:  // JMP
                    set_pc(regs_[a]);
                    return StepResult{Stop::Retired, 0, 0, true};
            }
        }
        case OpClass::CompactBranch: {
            const std::uint32_t target = regs_[kPc] + 2 + static_cast<std::uint32_t>(d.immediate);
            if (d.op <= 13) {
                if (condition_holds(d.op, regs_[kFlags])) {
                    set_pc(target);
                    return StepResult{Stop::Retired, 0, 0, true};
                }
                return retired;
            }
            if (d.op == 14) {
                if (!push(regs_[kPc] + 2)) {
                    return access_trap();
                }
            }
            set_pc(target);
            return StepResult{Stop::Retired, 0, 0, true};
        }
        case OpClass::Normal: {
            const unsigned op = d.op;
            const unsigned a = d.a;
            const unsigned b = d.b;
            const auto d8 = static_cast<std::int32_t>(static_cast<std::int8_t>(d.immediate));
            const std::uint32_t address = regs_[b] + static_cast<std::uint32_t>(d8);
            const std::uint32_t target = regs_[kPc] + 3 + static_cast<std::uint32_t>(d.immediate);
            switch (op) {
                case 0: {  // LD Rd,[Rb+d8]
                    std::uint32_t value = 0;
                    if (!load(4, address, value)) {
                        return access_trap();
                    }
                    set_reg(a, value);
                    return retired;
                }
                case 1:  // ST
                    if (!store(4, address, regs_[a])) {
                        return access_trap();
                    }
                    return retired;
                case 2: {  // LDBU
                    std::uint32_t value = 0;
                    if (!load(1, address, value)) {
                        return access_trap();
                    }
                    set_reg(a, value);
                    return retired;
                }
                case 3: {  // LDBS
                    std::uint32_t value = 0;
                    if (!load(1, address, value)) {
                        return access_trap();
                    }
                    set_reg(a, static_cast<std::uint32_t>(
                                    static_cast<std::int32_t>(static_cast<std::int8_t>(value & 0xFFu))));
                    return retired;
                }
                case 4:  // STB
                    if (!store(1, address, regs_[a])) {
                        return access_trap();
                    }
                    return retired;
                case 5:  // LD Rd,#s8
                    set_reg(a, static_cast<std::uint32_t>(d8));
                    return retired;
                case 6:  // LD Rd,#u8
                    set_reg(a, static_cast<std::uint32_t>(d.immediate) & 0xFFu);
                    return retired;
                case 7:  // ADD
                    set_reg(a, add(regs_[a], static_cast<std::uint32_t>(d8), 0));
                    return retired;
                case 8:  // SUB
                    set_reg(a, sub(regs_[a], static_cast<std::uint32_t>(d8), 0));
                    return retired;
                case 9:  // CMP Rd,#s8
                    sub(regs_[a], static_cast<std::uint32_t>(d8), 0);
                    return retired;
                case 10:  // CMP Rd,#u8
                    sub(regs_[a], static_cast<std::uint32_t>(d.immediate) & 0xFFu, 0);
                    return retired;
                case 11:  // AND
                    set_reg(a, logic(regs_[a] & (static_cast<std::uint32_t>(d.immediate) & 0xFFu)));
                    return retired;
                case 12:  // OR
                    set_reg(a, logic(regs_[a] | (static_cast<std::uint32_t>(d.immediate) & 0xFFu)));
                    return retired;
                case 13:  // XOR
                    set_reg(a, logic(regs_[a] ^ (static_cast<std::uint32_t>(d.immediate) & 0xFFu)));
                    return retired;
                case 14:  // LEA
                    set_reg(a, address);
                    return retired;
                case 15:  // JMP rel16
                    set_pc(target);
                    return StepResult{Stop::Retired, 0, 0, true};
                case 16:  // CALL rel16
                    if (!push(regs_[kPc] + 3)) {
                        return access_trap();
                    }
                    set_pc(target);
                    return StepResult{Stop::Retired, 0, 0, true};
                case 17: {  // LDBU Rd,[PC+d8]
                    std::uint32_t value = 0;
                    if (!load(1, regs_[kPc] + static_cast<std::uint32_t>(d8), value)) {
                        return access_trap();
                    }
                    set_reg(a, value);
                    return retired;
                }
                case 18: {  // LDBS Rd,[PC+d8]
                    std::uint32_t value = 0;
                    if (!load(1, regs_[kPc] + static_cast<std::uint32_t>(d8), value)) {
                        return access_trap();
                    }
                    set_reg(a, static_cast<std::uint32_t>(
                                    static_cast<std::int32_t>(static_cast<std::int8_t>(value & 0xFFu))));
                    return retired;
                }
                case 19: {  // SETcc
                    const bool set = condition_holds(b, regs_[kFlags]);
                    set_reg(a, set ? 1u : 0u);
                    return retired;
                }
                case 20:
                case 21:
                case 22: {  // shifts by immediate
                    // The shift kind is the case, not the opcode: passing `op` sent
                    // every immediate shift to the default (arithmetic right), so
                    // `shl r7, #2` shifted right instead and every scaled index came
                    // out zero.
                    const std::uint32_t count = static_cast<std::uint32_t>(d.immediate) & 0xFFu;
                    set_reg(a, shift(11u + (op - 20u), regs_[a], count));
                    return retired;
                }
                case 23:  // PUSH #mask
                    for (unsigned bit = 0; bit < 16; ++bit) {
                        if ((static_cast<std::uint32_t>(d.immediate) >> bit) & 1u) {
                            if (!push(regs_[bit])) {
                                return access_trap();
                            }
                        }
                    }
                    return retired;
                case 24:  // POP #mask
                    for (unsigned bit = 16; bit-- > 0;) {
                        if ((static_cast<std::uint32_t>(d.immediate) >> bit) & 1u) {
                            std::uint32_t value = 0;
                            if (!pop(value)) {
                                return access_trap();
                            }
                            set_reg(bit, value);
                        }
                    }
                    return retired;
                case 25:
                case 26: {  // DIV / DIVS
                    const std::uint32_t divisor = regs_[b];
                    if (divisor == 0) {
                        return enter_trap(3);
                    }
                    std::uint32_t r = 0;
                    if (op == 25) {
                        r = regs_[a] / divisor;
                    } else {
                        const auto left = static_cast<std::int32_t>(regs_[a]);
                        const auto right = static_cast<std::int32_t>(divisor);
                        if (left == INT32_MIN && right == -1) {
                            return enter_trap(3);
                        }
                        r = static_cast<std::uint32_t>(left / right);
                    }
                    set_reg(a, r);
                    nz(r);
                    set_flag(kC, false);
                    set_flag(kV, false);
                    return retired;
                }
                case 27: {  // SXTB
                    const auto r = static_cast<std::uint32_t>(
                        static_cast<std::int32_t>(static_cast<std::int8_t>(regs_[a] & 0xFFu)));
                    set_reg(a, r);
                    nz(r);
                    set_flag(kC, false);
                    set_flag(kV, false);
                    return retired;
                }
                case 28: {  // LEAVE
                    const std::uint32_t mask = static_cast<std::uint32_t>(d.immediate);
                    set_sp(regs_[13] - 4u * static_cast<std::uint32_t>(popcount16(mask)));
                    for (unsigned bit = 16; bit-- > 0;) {
                        if ((mask >> bit) & 1u) {
                            std::uint32_t value = 0;
                            if (!pop(value)) {
                                return access_trap();
                            }
                            set_reg(bit, value);
                        }
                    }
                    std::uint32_t frame = 0;
                    if (!load(4, regs_[kSp], frame)) {
                        return access_trap();
                    }
                    set_reg(13, frame);
                    regs_[kSp] += 4;
                    return retired;
                }
                case 29: {  // LDHU
                    std::uint32_t value = 0;
                    if (!load(2, address, value)) {
                        return access_trap();
                    }
                    set_reg(a, value);
                    return retired;
                }
                case 30:  // STH
                    if (!store(2, address, regs_[a])) {
                        return access_trap();
                    }
                    return retired;
                default: {  // 31 LDHS
                    std::uint32_t value = 0;
                    if (!load(2, address, value)) {
                        return access_trap();
                    }
                    set_reg(a, static_cast<std::uint32_t>(
                                    static_cast<std::int32_t>(static_cast<std::int16_t>(value & 0xFFFFu))));
                    return retired;
                }
            }
        }
        case OpClass::Generic: {
            const Operand& one = d.op1;
            const Operand& two = d.op2;
            const auto value_of = [this](const Operand& operand) -> std::uint32_t {
                if (operand.mode == 0) {
                    return regs_[operand.reg];
                }
                if (operand.mode == 1) {
                    return static_cast<std::uint32_t>(operand.value);
                }
                return regs_[operand.reg] + static_cast<std::uint32_t>(operand.value);
            };
            const auto resolve = [this](const Operand& operand, unsigned size) -> std::uint32_t {
                if (operand.mode == 4) {
                    regs_[operand.reg] -= size;
                    return regs_[operand.reg];
                }
                if (operand.mode == 0) {
                    return regs_[operand.reg];
                }
                return regs_[operand.reg] + static_cast<std::uint32_t>(operand.value);
            };
            const auto post = [this](const Operand& operand, unsigned size) {
                if (operand.mode == 3) {
                    regs_[operand.reg] += size;
                }
            };
            switch (d.op) {
                case 0x00:
                    set_reg(one.reg, value_of(two));
                    return retired;
                case 0x01:
                    set_reg(one.reg, add(regs_[one.reg], value_of(two), 0));
                    return retired;
                case 0x02:
                    set_reg(one.reg, add(regs_[one.reg], value_of(two), flag(kC) ? 1u : 0u));
                    return retired;
                case 0x03:
                    set_reg(one.reg, sub(regs_[one.reg], value_of(two), 0));
                    return retired;
                case 0x04:
                    set_reg(one.reg, sub(regs_[one.reg], value_of(two), flag(kC) ? 1u : 0u));
                    return retired;
                case 0x05:
                    set_reg(one.reg, logic(regs_[one.reg] & value_of(two)));
                    return retired;
                case 0x06:
                    set_reg(one.reg, logic(regs_[one.reg] | value_of(two)));
                    return retired;
                case 0x07:
                    set_reg(one.reg, logic(regs_[one.reg] ^ value_of(two)));
                    return retired;
                case 0x08:
                    sub(regs_[one.reg], value_of(two), 0);
                    return retired;
                case 0x09: {
                    const std::uint32_t r = regs_[one.reg] * value_of(two);
                    set_reg(one.reg, r);
                    nz(r);
                    return retired;
                }
                case 0x0A: {
                    const std::uint64_t r =
                        static_cast<std::uint64_t>(regs_[one.reg]) * value_of(two);
                    set_reg(one.reg, static_cast<std::uint32_t>(r >> 32));
                    nz(static_cast<std::uint32_t>(r >> 32));
                    return retired;
                }
                case 0x0B:
                case 0x0C:
                case 0x0D:
                    set_reg(one.reg, shift(d.op, regs_[one.reg], value_of(two)));
                    return retired;
                case 0x0E: {  // LD
                    std::uint32_t value = 0;
                    const std::uint32_t addr = resolve(two, 4);
                    if (!load(4, addr, value)) {
                        return access_trap();
                    }
                    set_reg(one.reg, value);
                    post(two, 4);
                    return retired;
                }
                case 0x0F: {  // ST
                    const std::uint32_t addr = resolve(two, 4);
                    if (!store(4, addr, regs_[one.reg])) {
                        return access_trap();
                    }
                    post(two, 4);
                    return retired;
                }
                case 0x10: {  // LDBU
                    std::uint32_t value = 0;
                    const std::uint32_t addr = resolve(two, 1);
                    if (!load(1, addr, value)) {
                        return access_trap();
                    }
                    set_reg(one.reg, value);
                    post(two, 1);
                    return retired;
                }
                case 0x11: {  // LDBS
                    std::uint32_t value = 0;
                    const std::uint32_t addr = resolve(two, 1);
                    if (!load(1, addr, value)) {
                        return access_trap();
                    }
                    set_reg(one.reg, static_cast<std::uint32_t>(
                                         static_cast<std::int32_t>(static_cast<std::int8_t>(value & 0xFFu))));
                    post(two, 1);
                    return retired;
                }
                case 0x12: {  // STB
                    const std::uint32_t addr = resolve(two, 1);
                    if (!store(1, addr, regs_[one.reg])) {
                        return access_trap();
                    }
                    post(two, 1);
                    return retired;
                }
                case 0x13:
                    set_reg(one.reg, resolve(two, 1));
                    return retired;
                case 0x14: {  // NEG
                    const std::uint32_t r = sub(0, regs_[one.reg], 0);
                    set_reg(one.reg, r);
                    return retired;
                }
                case 0x15: {
                    const std::uint32_t r = ~regs_[one.reg];
                    set_reg(one.reg, r);
                    nz(r);
                    set_flag(kC, false);
                    set_flag(kV, false);
                    return retired;
                }
                case 0x16: {
                    const auto r = static_cast<std::uint32_t>(
                        static_cast<std::int32_t>(static_cast<std::int8_t>(regs_[one.reg] & 0xFFu)));
                    set_reg(one.reg, r);
                    nz(r);
                    return retired;
                }
                case 0x17:
                case 0x18: {  // DIV / DIVS
                    const std::uint32_t divisor = value_of(two);
                    if (divisor == 0) {
                        return enter_trap(3);
                    }
                    const std::uint32_t r =
                        d.op == 0x17
                            ? regs_[one.reg] / divisor
                            : static_cast<std::uint32_t>(static_cast<std::int32_t>(regs_[one.reg]) /
                                                         static_cast<std::int32_t>(divisor));
                    set_reg(one.reg, r);
                    nz(r);
                    set_flag(kC, false);
                    set_flag(kV, false);
                    return retired;
                }
                case 0x19:
                    set_pc(value_of(one));
                    return StepResult{Stop::Retired, 0, 0, true};
                case 0x1A:
                    if (!push(regs_[kPc] + d.length)) {
                        return access_trap();
                    }
                    set_pc(value_of(one));
                    return StepResult{Stop::Retired, 0, 0, true};
                case 0x1B: {
                    const auto r = static_cast<std::uint32_t>(
                        static_cast<std::int32_t>(static_cast<std::int16_t>(regs_[one.reg] & 0xFFFFu)));
                    set_reg(one.reg, r);
                    nz(r);
                    return retired;
                }
                case 0x1C: {
                    std::uint32_t value = 0;
                    const std::uint32_t addr = resolve(two, 2);
                    if (!load(2, addr, value)) {
                        return access_trap();
                    }
                    set_reg(one.reg, value);
                    post(two, 2);
                    return retired;
                }
                case 0x1D: {
                    std::uint32_t value = 0;
                    const std::uint32_t addr = resolve(two, 2);
                    if (!load(2, addr, value)) {
                        return access_trap();
                    }
                    set_reg(one.reg, static_cast<std::uint32_t>(
                                         static_cast<std::int32_t>(static_cast<std::int16_t>(value & 0xFFFFu))));
                    post(two, 2);
                    return retired;
                }
                default: {  // 0x1E STH
                    const std::uint32_t addr = resolve(two, 2);
                    if (!store(2, addr, regs_[one.reg])) {
                        return access_trap();
                    }
                    post(two, 2);
                    return retired;
                }
            }
        }
        case OpClass::LongInt: {
            const auto address = static_cast<std::uint32_t>(d.immediate);
            switch (d.op) {
                case 0: {
                    std::uint32_t value = 0;
                    if (!load(1, address, value)) {
                        return access_trap();
                    }
                    set_reg(d.a, value);
                    return retired;
                }
                case 1: {
                    std::uint32_t value = 0;
                    if (!load(1, address, value)) {
                        return access_trap();
                    }
                    set_reg(d.a, static_cast<std::uint32_t>(
                                     static_cast<std::int32_t>(static_cast<std::int8_t>(value & 0xFFu))));
                    return retired;
                }
                case 2:
                    if (!store(1, address, regs_[d.a])) {
                        return access_trap();
                    }
                    return retired;
                case 3:
                    set_reg(d.a, regs_[kPc] + address);
                    return retired;
                case 4:
                    set_reg(d.a, regs_[kSp] + address);
                    return retired;
                case 5: {
                    std::uint32_t value = 0;
                    if (!load(2, address, value)) {
                        return access_trap();
                    }
                    set_reg(d.a, value);
                    return retired;
                }
                case 6:
                    if (!store(2, address, regs_[d.a])) {
                        return access_trap();
                    }
                    return retired;
                default: {
                    std::uint32_t value = 0;
                    if (!load(2, address, value)) {
                        return access_trap();
                    }
                    set_reg(d.a, static_cast<std::uint32_t>(
                                     static_cast<std::int32_t>(static_cast<std::int16_t>(value & 0xFFFFu))));
                    return retired;
                }
            }
        }
        case OpClass::FpReg: {
            const unsigned fd = d.a;
            const unsigned fs = d.b;
            switch (d.op) {
                case 0:
                    set_freg(fd, f_[fd] + f_[fs]);
                    return retired;
                case 1:
                    set_freg(fd, f_[fd] - f_[fs]);
                    return retired;
                case 2:
                    set_freg(fd, f_[fd] * f_[fs]);
                    return retired;
                case 3:
                    set_freg(fd, f_[fd] / f_[fs]);
                    return retired;
                case 4:
                    set_freg(fd, -f_[fd]);
                    return retired;
                case 5:
                    set_freg(fd, std::fabs(f_[fd]));
                    return retired;
                case 6:
                    set_freg(fd, std::sqrt(f_[fd]));
                    return retired;
                case 7:
                    set_freg(fd, f_[fs]);
                    return retired;
                case 8: {  // FCMP
                    const double left = f_[fd];
                    const double right = f_[fs];
                    const bool unordered = std::isnan(left) || std::isnan(right);
                    set_flag(kZ, !unordered && left == right);
                    set_flag(kN, !unordered && left < right);
                    set_flag(kC, false);
                    set_flag(kV, unordered);
                    return retired;
                }
                default:  // FRND: round to binary32 precision
                    set_freg(fd, static_cast<double>(static_cast<float>(f_[fd])));
                    return retired;
            }
        }
        case OpClass::FpMem:
        case OpClass::FpMemWide: {
            const unsigned size = (d.op == 0 || d.op == 1) ? 8u : 4u;
            // F4's mode 01 is [Rb+d8]; only FA's mode 01 is [PC+d32].
            const bool pc_relative = d.kind == OpClass::FpMemWide && d.op1.mode == 1;
            std::uint32_t address = 0;
            if (pc_relative) {
                address = regs_[kPc] + static_cast<std::uint32_t>(d.immediate);
            } else if (d.op1.mode == 2) {  // [Rb]+
                address = regs_[d.b];
            } else if (d.op1.mode == 3) {  // -[Rb]
                regs_[d.b] -= size;
                address = regs_[d.b];
            } else {
                address = regs_[d.b] + static_cast<std::uint32_t>(d.immediate);
            }
            std::uint32_t low = 0;
            std::uint32_t high = 0;
            if (d.op == 0 || d.op == 2) {  // FLD, FLDS
                if (size == 8) {
                    if (!load(4, address, low) || !load(4, address + 4, high)) {
                        return access_trap();
                    }
                    set_freg(d.a, bits_double(static_cast<std::uint64_t>(low) |
                                              (static_cast<std::uint64_t>(high) << 32)));
                } else {
                    if (!load(4, address, low)) {
                        return access_trap();
                    }
                    float narrowed = 0.0F;
                    std::memcpy(&narrowed, &low, sizeof narrowed);
                    set_freg(d.a, static_cast<double>(narrowed));
                }
            } else {  // FST, FSTS
                if (size == 8) {
                    const std::uint64_t bits = double_bits(f_[d.a]);
                    if (!store(4, address, static_cast<std::uint32_t>(bits)) ||
                        !store(4, address + 4, static_cast<std::uint32_t>(bits >> 32))) {
                        return access_trap();
                    }
                } else {
                    const float narrowed = static_cast<float>(f_[d.a]);
                    std::uint32_t bits = 0;
                    std::memcpy(&bits, &narrowed, sizeof bits);
                    if (!store(4, address, bits)) {
                        return access_trap();
                    }
                }
            }
            if (d.op1.mode == 2) {
                regs_[d.b] += size;
            }
            return retired;
        }
        case OpClass::FpConvert: {
            const unsigned fd = d.a;
            const unsigned r = d.b;
            switch (d.op) {
                case 0:
                    set_freg(fd, static_cast<double>(static_cast<std::int32_t>(regs_[r])));
                    return retired;
                case 1:
                    set_freg(fd, static_cast<double>(regs_[r]));
                    return retired;
                case 2: {
                    const double value = f_[fd];
                    if (std::isnan(value) || value < -2147483648.0 || value > 2147483647.0) {
                        return enter_trap(3);
                    }
                    set_reg(r, static_cast<std::uint32_t>(static_cast<std::int32_t>(value)));
                    return retired;
                }
                default: {
                    const double value = f_[fd];
                    if (std::isnan(value) || value < 0.0 || value > 4294967295.0) {
                        return enter_trap(3);
                    }
                    set_reg(r, static_cast<std::uint32_t>(value));
                    return retired;
                }
            }
        }
        case OpClass::FpStack: {
            if (d.op == 0) {
                regs_[kSp] -= 8;
                const std::uint64_t bits = double_bits(f_[d.a]);
                if (!store(4, regs_[kSp], static_cast<std::uint32_t>(bits)) ||
                    !store(4, regs_[kSp] + 4, static_cast<std::uint32_t>(bits >> 32))) {
                    return access_trap();
                }
                return retired;
            }
            std::uint32_t low = 0;
            std::uint32_t high = 0;
            if (!load(4, regs_[kSp], low) || !load(4, regs_[kSp] + 4, high)) {
                return access_trap();
            }
            set_freg(d.a, bits_double(static_cast<std::uint64_t>(low) |
                                      (static_cast<std::uint64_t>(high) << 32)));
            regs_[kSp] += 8;
            return retired;
        }
        case OpClass::Enter: {
            const std::uint32_t frame = static_cast<std::uint32_t>(d.immediate);
            const std::uint32_t mask = d.address;
            regs_[kSp] -= 4;
            if (!store(4, regs_[kSp], regs_[13])) {
                return access_trap();
            }
            set_reg(13, regs_[kSp]);
            for (unsigned bit = 0; bit < 16; ++bit) {
                if ((mask >> bit) & 1u) {
                    if (!push(regs_[bit])) {
                        return access_trap();
                    }
                }
            }
            regs_[kSp] -= frame;
            return retired;
        }
        case OpClass::Wide: {
            const auto target = d.address;
            const auto signed_value = static_cast<std::uint32_t>(d.immediate);
            switch (d.op) {
                case 0:
                    set_pc(target);
                    return StepResult{Stop::Retired, 0, 0, true};
                case 1:
                    if (!push(regs_[kPc] + 6)) {
                        return access_trap();
                    }
                    set_pc(target);
                    return StepResult{Stop::Retired, 0, 0, true};
                case 2:
                case 3: {
                    std::uint32_t loaded = 0;
                    if (!load(4, target, loaded)) {
                        return access_trap();
                    }
                    if (d.op == 3 && !push(regs_[kPc] + 6)) {
                        return access_trap();
                    }
                    set_pc(loaded);
                    return StepResult{Stop::Retired, 0, 0, true};
                }
                case 4:
                    set_reg(d.a, regs_[kPc] + signed_value);
                    return retired;
                case 5:
                    set_reg(d.a, regs_[kSp] + signed_value);
                    return retired;
                case 6: {
                    std::uint32_t value = 0;
                    if (!load(4, regs_[kPc] + signed_value, value)) {
                        return access_trap();
                    }
                    set_reg(d.a, value);
                    return retired;
                }
                case 7: {
                    std::uint32_t value = 0;
                    if (!load(1, regs_[kPc] + signed_value, value)) {
                        return access_trap();
                    }
                    set_reg(d.a, value);
                    return retired;
                }
                case 8: {
                    std::uint32_t value = 0;
                    if (!load(1, regs_[kPc] + signed_value, value)) {
                        return access_trap();
                    }
                    set_reg(d.a, static_cast<std::uint32_t>(
                                     static_cast<std::int32_t>(static_cast<std::int8_t>(value & 0xFFu))));
                    return retired;
                }
                case 9: {
                    std::uint32_t value = 0;
                    if (!load(2, regs_[kPc] + signed_value, value)) {
                        return access_trap();
                    }
                    set_reg(d.a, value);
                    return retired;
                }
                case 0xA:
                    set_reg(d.a, add(regs_[d.a], target, 0));
                    return retired;
                case 0xB:
                    set_reg(d.a, sub(regs_[d.a], target, 0));
                    return retired;
                case 0xC:
                    sub(regs_[d.a], target, 0);
                    return retired;
                case 0xD:
                    set_reg(d.a, logic(regs_[d.a] & target));
                    return retired;
                case 0xE:
                    set_reg(d.a, logic(regs_[d.a] | target));
                    return retired;
                default:
                    set_reg(d.a, logic(regs_[d.a] ^ target));
                    return retired;
            }
        }
        case OpClass::Reserved:
        default:
            return enter_trap(2);
    }
}

bool Machine::guest_string(std::uint32_t address, std::string& value) const {
    value.clear();
    for (std::uint32_t offset = 0; offset < 4096; ++offset) {
        std::uint8_t byte = 0;
        if (memory_.read8(address + offset, byte) != Access::Ok) {
            return false;
        }
        if (byte == 0) {
            return true;
        }
        value.push_back(static_cast<char>(byte));
    }
    return false;
}

bool Machine::guest_write_u32(std::uint32_t address, std::uint32_t value) {
    for (std::uint32_t index = 0; index < 4; ++index) {
        if (memory_.write8(address + index,
                           static_cast<std::uint8_t>((value >> (index * 8U)) & 0xFFU)) !=
            Access::Ok) {
            return false;
        }
    }
    return true;
}

std::int32_t Machine::block_command(std::uint32_t command, std::uint32_t a,
                                    std::uint32_t b, std::uint32_t c) {
    switch (command) {
        case 1: {  // read(fd, buffer, count)
            std::vector<std::uint8_t> buffer(c);
            const std::uint32_t got =
                files_->read(a, buffer.data(), c);
            if (got > c) {
                return static_cast<std::int32_t>(kFsIoError);
            }
            for (std::uint32_t index = 0; index < got; ++index) {
                if (memory_.write8(b + index, buffer[index]) != Access::Ok) {
                    return static_cast<std::int32_t>(kFsIoError);
                }
            }
            return static_cast<std::int32_t>(got);
        }
        case 2: {  // write(fd, buffer, count)
            std::vector<std::uint8_t> buffer(c);
            for (std::uint32_t index = 0; index < c; ++index) {
                if (memory_.read8(b + index, buffer[index]) != Access::Ok) {
                    return static_cast<std::int32_t>(kFsIoError);
                }
            }
            return static_cast<std::int32_t>(files_->write(a, buffer.data(), c));
        }
        case 3:  // seek(fd, offset, whence)
            return static_cast<std::int32_t>(files_->seek(
                a, static_cast<std::int32_t>(b), c));
        case 4:  // close(fd)
            return static_cast<std::int32_t>(files_->close(a));
        case 5: {  // open(path, flags)
            std::string path;
            if (!guest_string(a, path)) {
                return static_cast<std::int32_t>(kFsInvalid);
            }
            return static_cast<std::int32_t>(files_->open(path, b));
        }
        case 6: {  // unlink(path)
            std::string path;
            if (!guest_string(a, path)) {
                return static_cast<std::int32_t>(kFsInvalid);
            }
            return static_cast<std::int32_t>(files_->unlink(path));
        }
        case 7: {  // rename(from, to)
            std::string from;
            std::string to;
            if (!guest_string(a, from) || !guest_string(b, to)) {
                return static_cast<std::int32_t>(kFsInvalid);
            }
            return static_cast<std::int32_t>(files_->rename(from, to));
        }
        case 8: {  // stat(path, buffer, capacity)
            std::string path;
            if (!guest_string(a, path)) {
                return static_cast<std::int32_t>(kFsInvalid);
            }
            if (c < fs_stat::Size) {
                return static_cast<std::int32_t>(kFsInvalid);
            }
            HostFileSystem::StatResult result;
            const std::uint32_t status = files_->stat(path, result);
            if (status != 0) {
                return static_cast<std::int32_t>(status);
            }
            if (!guest_write_u32(b, result.size) ||
                !guest_write_u32(b + 4, result.mode) ||
                !guest_write_u32(b + 8, result.modified) ||
                !guest_write_u32(b + 12, 0)) {
                return static_cast<std::int32_t>(kFsInvalid);
            }
            return 0;
        }
        case 9: {  // truncate(path, length)
            std::string path;
            if (!guest_string(a, path)) {
                return static_cast<std::int32_t>(kFsInvalid);
            }
            return static_cast<std::int32_t>(files_->truncate(path, b));
        }
        case 10: {  // getcwd(buffer, capacity)
            std::string path;
            const std::uint32_t cwd_status = files_->getcwd(path);
            if (cwd_status != 0) {
                return static_cast<std::int32_t>(cwd_status);
            }
            if (b < path.size() + 1) {
                return static_cast<std::int32_t>(kFsInvalid);
            }
            for (std::size_t index = 0; index < path.size(); ++index) {
                if (memory_.write8(a + static_cast<std::uint32_t>(index),
                                   static_cast<std::uint8_t>(path[index])) !=
                    Access::Ok) {
                    return static_cast<std::int32_t>(kFsInvalid);
                }
            }
            if (memory_.write8(a + static_cast<std::uint32_t>(path.size()), 0) !=
                Access::Ok) {
                return static_cast<std::int32_t>(kFsInvalid);
            }
            return static_cast<std::int32_t>(path.size());
        }
        case 11: {  // chdir(path)
            std::string path;
            if (!guest_string(a, path)) {
                return static_cast<std::int32_t>(kFsInvalid);
            }
            return static_cast<std::int32_t>(files_->chdir(path));
        }
        default:
            return static_cast<std::int32_t>(kFsIoError);
    }
}

}  // namespace kr232
