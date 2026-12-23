#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "kr32/isa/encoding.h"

namespace kr32::core {

inline constexpr std::uint32_t kGuardBase = 0x0000'0000;
inline constexpr std::uint32_t kGuardSize = 0x0001'0000;
inline constexpr std::uint32_t kRamBase = 0x0001'0000;
inline constexpr std::uint32_t kRomBase = 0xFFFF'0000;
inline constexpr std::uint32_t kRomSize = 0x0001'0000;
inline constexpr std::uint32_t kDefaultRamSize = 128U * 1024U * 1024U;

inline constexpr std::uint32_t kFlagZ = 1U << 0;
inline constexpr std::uint32_t kFlagN = 1U << 1;
inline constexpr std::uint32_t kFlagC = 1U << 2;
inline constexpr std::uint32_t kFlagV = 1U << 3;
inline constexpr std::uint32_t kFlagI = 1U << 4;
inline constexpr std::uint32_t kFlagK = 1U << 5;

inline constexpr std::uint32_t kVectorInvalidOpcode = 1;
inline constexpr std::uint32_t kVectorDivideByZero = 2;
inline constexpr std::uint32_t kVectorBreakpoint = 3;
inline constexpr std::uint32_t kVectorPageFault = 4;
inline constexpr std::uint32_t kVectorGeneralProtection = 5;
inline constexpr std::uint32_t kVectorAlignment = 6;
inline constexpr std::uint32_t kVectorDoubleFault = 7;

inline constexpr std::uint32_t kPageSize = 0x1000;
inline constexpr std::uint32_t kPageOffsetMask = 0x0FFF;
inline constexpr std::uint32_t kPageFrameMask = 0xFFFF'F000;

inline constexpr std::uint32_t kPteValid = 1U << 0;
inline constexpr std::uint32_t kPteWritable = 1U << 1;
inline constexpr std::uint32_t kPteUser = 1U << 2;
inline constexpr std::uint32_t kPteExecutable = 1U << 3;
inline constexpr std::uint32_t kPteAccessed = 1U << 4;
inline constexpr std::uint32_t kPteDirty = 1U << 5;
inline constexpr std::uint32_t kPteGlobal = 1U << 6;
inline constexpr std::uint32_t kPtePageSize = 1U << 7;

inline constexpr std::uint32_t kMctlPaging = 1U << 0;
inline constexpr std::uint32_t kMctlWriteProtect = 1U << 1;

enum class FaultKind {
    None,
    InvalidOpcode,
    DivideByZero,
    Breakpoint,
    PageFault,
    GeneralProtection,
    Alignment,
    DoubleFault,
    SoftwareInterrupt,
    Limit,
};

class DeviceBus;

struct Fault {
    FaultKind kind = FaultKind::None;
    std::uint32_t vector = 0;
    std::uint32_t address = 0;
    std::uint32_t code = 0;
    // The access that produced the fault, when the fault came from a memory
    // access: 1, 2 or 4 bytes, and whether it was a store or an instruction
    // fetch. Instruction traps such as #UD carry width 0.
    std::uint32_t width = 0;
    bool write = false;
    bool fetch = false;
};

struct StepResult {
    enum class Kind {
        Retired,
        Halted,
        Raised,
        FaultDelivered,
    };

    Kind kind = Kind::Retired;
    Fault fault{};
};

class Machine {
public:
    struct Options {
        std::uint32_t ram_size = kDefaultRamSize;
        std::uint32_t core_id = 0;
        bool exceptions_enabled = true;
        std::shared_ptr<std::vector<std::uint8_t>> shared_ram;
        std::function<bool(Machine&, std::uint32_t)> syscall_handler;

        Options() = default;
        Options(std::uint32_t ram, std::uint32_t core = 0, bool exceptions = true)
            : ram_size(ram), core_id(core), exceptions_enabled(exceptions) {}
    };

    Machine();
    explicit Machine(Options options);

    // Boot reset: PC comes from the first ROM word, SP/KSP are top of RAM.
    void reset();

    // Explicit reset used by raw-image tests and the CLI.
    void reset(std::uint32_t pc, std::uint32_t sp = 0);

    // Builds argc/argv on the guest stack, lowers SP below the argument block,
    // and places argc in R0 and argv in R1 for the startup stub to forward.
    [[nodiscard]] bool setup_arguments(
        const std::vector<std::string>& arguments,
        std::string_view program_name, std::string& error);

    [[nodiscard]] bool load_image(std::uint32_t address,
                                  const std::uint8_t* data,
                                  std::size_t size);
    [[nodiscard]] bool load_image(std::uint32_t address,
                                  const std::vector<std::uint8_t>& data);
    // Zeroes `size` bytes at `address`. The range must lie in RAM or ROM;
    // returns false when it does not, so callers can report a bad .bss.
    [[nodiscard]] bool zero_memory(std::uint32_t address, std::size_t size);
    void attach_devices(DeviceBus* devices, bool tick_devices = true);
    [[nodiscard]] DeviceBus* devices() const { return devices_; }
    void invalidate_reservation();
    [[nodiscard]] std::uint64_t write_generation() const { return write_generation_; }

    [[nodiscard]] StepResult step();
    [[nodiscard]] StepResult run(std::uint64_t max_steps);

    [[nodiscard]] std::uint32_t reg(std::size_t index) const;
    void set_reg(std::size_t index, std::uint32_t value);

    [[nodiscard]] std::uint32_t pc() const { return pc_; }
    void set_pc(std::uint32_t value) { pc_ = value; }

    [[nodiscard]] std::uint32_t sp() const { return sp_; }
    void set_sp(std::uint32_t value) { sp_ = value; }

    [[nodiscard]] std::uint32_t flags() const { return flags_; }
    void set_flags(std::uint32_t value) { flags_ = value; }

    [[nodiscard]] std::uint64_t ticks() const { return ticks_; }
    [[nodiscard]] bool halted() const { return halted_; }
    [[nodiscard]] const Fault& fault() const { return fault_; }

    // The first fault of the step, kept when handle_fault escalates to a double
    // fault: the double fault is what the machine halted on, but the original
    // access is what a report needs.
    [[nodiscard]] const Fault& fault_origin() const { return fault_origin_; }

    [[nodiscard]] bool paging_enabled() const { return (mctl_ & kMctlPaging) != 0; }
    [[nodiscard]] bool kernel_mode() const { return flag(kFlagK); }
    [[nodiscard]] std::uint32_t core_id() const { return core_id_; }

    using SyscallHandler = std::function<bool(Machine&, std::uint32_t)>;
    void set_syscall_handler(SyscallHandler handler);
    void halt(std::uint32_t exit_code);
    [[nodiscard]] bool exit_code_set() const { return exit_code_set_; }
    [[nodiscard]] std::uint32_t exit_code() const { return exit_code_; }

    [[nodiscard]] std::uint64_t fpr(std::size_t index) const;
    void set_fpr(std::size_t index, std::uint64_t value);
    [[nodiscard]] float tile_value(std::size_t tile, std::size_t index) const;
    void set_tile_value(std::size_t tile, std::size_t index, float value);
    [[nodiscard]] std::uint32_t tsp() const { return tsp_; }
    void set_tsp(std::uint32_t value) { tsp_ = value; }

    // Inter-processor block hook: set a pending hardware interrupt line.
    void raise_interrupt(std::uint32_t line);

    [[nodiscard]] std::uint32_t ram_base() const { return kRamBase; }
    [[nodiscard]] std::uint32_t ram_size() const {
        return static_cast<std::uint32_t>(ram_->size());
    }
    [[nodiscard]] std::uint32_t stack_top() const { return (kRamBase + ram_size()) & ~15U; }

    // Virtual accesses use the current mode and page tables.
    [[nodiscard]] bool read8(std::uint32_t address, std::uint8_t& value) const;
    [[nodiscard]] bool write8(std::uint32_t address, std::uint8_t value);
    [[nodiscard]] bool read16(std::uint32_t address, std::uint16_t& value) const;
    [[nodiscard]] bool write16(std::uint32_t address, std::uint16_t value);
    [[nodiscard]] bool read32(std::uint32_t address, std::uint32_t& value) const;
    [[nodiscard]] bool write32(std::uint32_t address, std::uint32_t value);

    // Bulk guest-memory services behind the host's mem_copy/mem_fill syscalls.
    // Both validate the whole virtual range in the current address space before
    // touching memory, so a rejected range has no partial effect. copy_memory
    // is memmove-safe; fill_memory repeats the low `element_size` bytes of
    // `pattern` (element_size 1, 2, or 4). Return false on a bad range or
    // element size.
    [[nodiscard]] bool copy_memory(std::uint32_t destination,
                                   std::uint32_t source,
                                   std::uint32_t count);
    [[nodiscard]] bool fill_memory(std::uint32_t destination,
                                   std::uint32_t pattern,
                                   std::uint32_t element_size,
                                   std::uint32_t count);

    // The host bytes behind [address, address + count) when every page of the
    // range identity-maps into RAM in the current address space, or nullptr
    // otherwise. The caller must already have validated the range for the
    // access it intends (valid_virtual_range); this method only proves the
    // range can be reached through the RAM image instead of page by page. A
    // caller that stores through the pointer calls note_host_write() so the
    // reservation and write generation match a guest store.
    [[nodiscard]] std::uint8_t* identity_ram_bytes(std::uint32_t address,
                                                   std::uint32_t count);
    // Completes a write performed through identity_ram_bytes(): drops any
    // reservation and advances the write generation.
    void note_host_write();

    // True when every byte of [address, address + count) is mapped for a load
    // (write == false) or a store, without touching memory. A host device that
    // receives a guest pointer uses this before it acts on the range, so a bad
    // address becomes a status instead of a fault. A range that overflows the
    // 32-bit address space is false.
    [[nodiscard]] bool valid_virtual_range(std::uint32_t address,
                                           std::uint32_t count,
                                           bool write) const;

    // Physical accesses bypass translation; used for page-table setup/debug.
    // The device-register window accepts only an aligned 32-bit access: the
    // narrow helpers and unaligned word helpers return false there, before any
    // device side effect. The VRAM aperture stays byte-addressable.
    [[nodiscard]] bool read_physical8(std::uint32_t address, std::uint8_t& value) const;
    [[nodiscard]] bool write_physical8(std::uint32_t address, std::uint8_t value);
    [[nodiscard]] bool read_physical16(std::uint32_t address, std::uint16_t& value) const;
    [[nodiscard]] bool write_physical16(std::uint32_t address, std::uint16_t value);
    [[nodiscard]] bool read_physical32(std::uint32_t address, std::uint32_t& value) const;
    [[nodiscard]] bool write_physical32(std::uint32_t address, std::uint32_t value);

    [[nodiscard]] bool read_control_register(std::uint32_t number, std::uint32_t& value) const;
    [[nodiscard]] bool write_control_register(std::uint32_t number, std::uint32_t value);

private:
    enum class Access {
        Fetch,
        Load,
        Store,
    };

    [[nodiscard]] StepResult execute(const isa::Instruction& instruction,
                                     std::uint32_t instruction_pc,
                                     std::uint32_t next_pc);
    [[nodiscard]] StepResult execute_fp(const isa::Instruction& instruction,
                                        std::uint32_t instruction_pc,
                                        std::uint32_t next_pc);
    [[nodiscard]] StepResult execute_matrix(const isa::Instruction& instruction,
                                            std::uint32_t instruction_pc,
                                            std::uint32_t next_pc);
    [[nodiscard]] StepResult raise(FaultKind kind,
                                   std::uint32_t vector,
                                   std::uint32_t address,
                                   std::uint32_t code = 0);
    // Raises a fault that already carries its access shape (width/write/fetch).
    [[nodiscard]] StepResult raise(const Fault& fault);
    [[nodiscard]] StepResult handle_fault(Fault fault, std::uint32_t victim_pc);
    [[nodiscard]] bool deliver(std::uint32_t vector,
                               std::uint32_t code,
                               std::uint32_t victim_pc);
    [[nodiscard]] bool translate(std::uint32_t virtual_address,
                                 Access access,
                                 std::uint32_t& physical_address,
                                 Fault& fault);
    [[nodiscard]] bool read_virtual8(std::uint32_t address,
                                     Access access,
                                     std::uint8_t& value,
                                     Fault& fault);
    [[nodiscard]] bool read_virtual16(std::uint32_t address,
                                      Access access,
                                      std::uint16_t& value,
                                      Fault& fault);
    [[nodiscard]] bool read_virtual32(std::uint32_t address,
                                      Access access,
                                      std::uint32_t& value,
                                      Fault& fault);
    [[nodiscard]] bool write_virtual8(std::uint32_t address,
                                      std::uint8_t value,
                                      Fault& fault);
    [[nodiscard]] bool write_virtual16(std::uint32_t address,
                                       std::uint16_t value,
                                       Fault& fault);
    [[nodiscard]] bool write_virtual32(std::uint32_t address,
                                       std::uint32_t value,
                                       Fault& fault);
    // Page-granular check that every byte of [address, address + count) is
    // present and accessible for a load (write == false) or store. Returns
    // false for an empty range that overflows the 32-bit address space.
    [[nodiscard]] bool validate_virtual_range(std::uint32_t address,
                                              std::uint32_t count,
                                              bool write);
    // True when every page of [address, address + count) identity-maps into RAM,
    // so the range can be reached directly through the RAM image.
    [[nodiscard]] bool range_is_identity_ram(std::uint32_t address,
                                             std::uint32_t count);
    [[nodiscard]] bool push32(std::uint32_t value);
    [[nodiscard]] bool pop32(std::uint32_t& value);

    [[nodiscard]] std::uint32_t payload(const isa::Instruction& instruction) const;
    [[nodiscard]] bool effective_address(const isa::Instruction& instruction,
                                         std::uint32_t instruction_pc,
                                         std::uint32_t& address) const;
    [[nodiscard]] bool indexed_address(const isa::Instruction& instruction,
                                       std::uint32_t& address) const;
    [[nodiscard]] bool condition_holds(std::uint32_t condition) const;
    [[nodiscard]] bool flag(std::uint32_t bit) const { return (flags_ & bit) != 0; }
    void set_flag(std::uint32_t bit, bool value);
    void set_zn(std::uint32_t result);
    void set_add_flags(std::uint32_t left, std::uint32_t right, std::uint32_t result);
    void set_sub_flags(std::uint32_t left, std::uint32_t right, std::uint32_t result);
    [[nodiscard]] Fault memory_fault(FaultKind kind,
                                     std::uint32_t vector,
                                     std::uint32_t address,
                                     std::uint32_t code) const;

    std::shared_ptr<std::vector<std::uint8_t>> ram_;
    std::vector<std::uint8_t> rom_;
    std::uint32_t regs_[16] = {};
    std::uint32_t pc_ = kRomBase;
    std::uint32_t sp_ = 0;
    std::uint32_t flags_ = kFlagK;
    std::uint64_t ticks_ = 0;
    bool halted_ = false;
    Fault fault_{};
    Fault fault_origin_{};

    std::uint32_t vtbr_ = 0;
    std::uint32_t esr_ = 0;
    std::uint32_t ksp_ = 0;
    std::uint32_t ptbr_ = 0;
    std::uint32_t far_ = 0;
    std::uint32_t mctl_ = 0;
    std::uint32_t imr_ = 0;
    std::uint32_t irq_ = 0;
    std::uint32_t core_id_ = 0;
    std::uint32_t tsp_ = 0;
    bool exceptions_enabled_ = true;
    SyscallHandler syscall_handler_;
    DeviceBus* devices_ = nullptr;
    bool tick_devices_ = true;
    std::uint64_t write_generation_ = 0;
    bool exit_code_set_ = false;
    std::uint32_t exit_code_ = 0;

    std::uint64_t fpr_[16] = {};
    float tiles_[16][16] = {};

    bool reservation_valid_ = false;
    std::uint32_t reservation_address_ = 0;
};

} // namespace kr32::core
