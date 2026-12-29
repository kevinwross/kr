#pragma once

#include <cstdint>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "kr32/core/machine.h"
#include "kr32/file_dialog.h"

#include <krcm/display/text_display.h>

namespace kr32::vm {

// Guest-visible SYSCALL ABI. All calls use R0..R3 and return in R0.
//   32 exit(code)                 33 putchar(char; also writes the DISPLAY)
//   34 getchar() -> int           35 open(path, flags) -> fd
//   36 close(fd)                  37 read(fd, buffer, count)
//   38 write(fd, buffer, count)   39 seek(fd, offset, whence)
//   40 time() -> seconds           41 random() -> uint32
//   42 argc()                      43 arg(index, buffer, size)
//   60 display(command, block, length) -> status or result
//   51 file_dialog(mode, flags, path, capacity) -> length or error
//   64 sleep(milliseconds) -> 0       (host releases the CPU for that long)
//   79 memory(block, length) -> count or -errno
//   77 mem_copy(destination, source, count) -> count or -errno   (deprecated)
//   78 mem_fill(destination, pattern, count, element_size) -> count or -errno
//
// SYS 61 is kr32's binding of the family memory hypercall
// (krcm/docs/memory-abi.md): the guest names a six-word request block and its
// exact byte length, and the host validates the block and both ranges before it
// moves a byte. The C library's memcpy/memmove/memset use it; vectors 77 and 78
// remain as raw services for a caller that wants the direct copy/fill form.
//
// SYS 60 is the kr32 binding of the common display family (docs/display-abi.md):
// one reserved vector for every command, R0 = command then result, R1 = the
// canonical 32-bit argument block, R2 = its byte length. The command numbers,
// argument-block layout and statuses are the shared ones in
// <krcm/display/display_abi.h>; the host owns the screen and the input queues.
namespace syscall {
inline constexpr std::uint32_t Exit = 32;
inline constexpr std::uint32_t PutChar = 33;
inline constexpr std::uint32_t GetChar = 34;
inline constexpr std::uint32_t Open = 35;
inline constexpr std::uint32_t Close = 36;
inline constexpr std::uint32_t Read = 37;
inline constexpr std::uint32_t Write = 38;
inline constexpr std::uint32_t Seek = 39;
inline constexpr std::uint32_t Time = 40;
inline constexpr std::uint32_t Random = 41;
inline constexpr std::uint32_t Argc = 42;
inline constexpr std::uint32_t Arg = 43;
// The family millisecond sleep service (ADR 0081): R0 = milliseconds, R0 = 0.
// The host blocks on the operating system's sleep, so the guest does not spin;
// an argument of 0 returns immediately. KR32 has no kernel involvement: the
// host handler answers vector 64 before the guest vector table is consulted,
// so `kr32 vm`, the debugger Session and the adapter all serve it the same way.
inline constexpr std::uint32_t Sleep = 64;
inline constexpr std::uint32_t Display = 60;
inline constexpr std::uint32_t FileDialog = file_dialog::Vector;
// The family memory hypercall (krcm/docs/memory-abi.md): R0 = the six-word
// request block address, R1 = its exact byte length; the result is the byte
// count or a negative status. The block names copy, move or fill.
inline constexpr std::uint32_t Memory = 61;
inline constexpr std::uint32_t Unlink = 52;
inline constexpr std::uint32_t Rename = 53;
inline constexpr std::uint32_t Stat = 54;
inline constexpr std::uint32_t Truncate = 55;
inline constexpr std::uint32_t GetCwd = 56;
inline constexpr std::uint32_t Chdir = 57;
inline constexpr std::uint32_t Dup = 58;
inline constexpr std::uint32_t Dup2 = 59;
// Raw bulk guest memory, kept for a caller that wants the direct form. The C
// library uses SYS 61 instead. Serviced by the host with the emulated MMU's
// translation; the whole destination and source ranges are validated before any
// byte moves, copy has memmove semantics and fill repeats the low
// `element_size` bytes of `pattern`. Success returns the byte count; a rejected
// range returns -EFAULT and a bad element size or overflowing range returns
// -EINVAL.
inline constexpr std::uint32_t MemCopy = 77;
inline constexpr std::uint32_t MemFill = 78;
} // namespace syscall

namespace stat_abi {
inline constexpr std::uint32_t Size = 16;
inline constexpr std::uint32_t Regular = 0x8000;
inline constexpr std::uint32_t Directory = 0x4000;
} // namespace stat_abi

// Guest-visible host results (R0), written as 32-bit two's-complement negative
// errno-style values. The existing codes keep their values; the path classes
// are distinct so a guest can tell a missing path from a permission failure
// and from a sandbox refusal. `-2` and `-13` are POSIX ENOENT/EACCES. `-100`
// is a kr32 host-ABI sandbox code with no POSIX errno name: it stays clear of
// `-1`, which this ABI already uses for generic I/O failure.
namespace host_error {
inline constexpr std::uint32_t Io = 0xFFFF'FFFFU;       // -1 generic I/O / failed call
inline constexpr std::uint32_t NoEntry = 0xFFFF'FFFEU;  // -2 ENOENT: path does not exist
inline constexpr std::uint32_t Invalid = 0xFFFF'FFFCU;  // -4 bad descriptor / argument / buffer
inline constexpr std::uint32_t NoSpace = 0xFFFF'FFFBU;  // -5 file quota exceeded
inline constexpr std::uint32_t Access = 0xFFFF'FFF3U;   // -13 EACCES: permission denied / read-only
inline constexpr std::uint32_t Fault = 0xFFFF'FFF2U;    // -14 EFAULT: guest memory fault
inline constexpr std::uint32_t Value = 0xFFFF'FFEAU;    // -22 EINVAL: bad argument
inline constexpr std::uint32_t Sandbox = 0xFFFF'FF9CU;  // -100 sandbox refusal (absolute / .. / escape)
} // namespace host_error

using FileDialogCallback =
    std::function<FileDialogResult(const FileDialogOptions&)>;

// Releases the calling host thread for `milliseconds` (0 returns immediately).
// Windows uses `Sleep`; Unix uses `nanosleep`, looping on EINTR with the
// remaining time. The kr32 host, the debugger Session and the adapter share
// this so SYS 64 blocks identically under every runner.
void sleep_milliseconds(std::uint32_t milliseconds);

// Copies guest argument `index` (R0) into the buffer at `address` (R1) of
// `size` (R2) bytes, NUL-terminated and truncated to size-1 bytes, and writes
// the byte count to R0. A bad index/size, a range that overflows or escapes
// the guest address space, or a failed guest store reports host_error::Invalid
// in R0. Shared by Host and the debugger Session so the two dispatchers agree.
[[nodiscard]] bool dispatch_argument(core::Machine& machine,
                                     const std::vector<std::string>& arguments);

struct HostOptions {
    std::string fs_root = ".";
    bool read_only = false;
    std::uint64_t quota = 1024U * 1024U;
    std::vector<std::string> args;
    std::string input;
    // Text for the common display device (SYS 60): queued on the line editor /
    // key queue one line at a time, when the guest polls. `display_input_given`
    // distinguishes an explicit empty script, which closes the source, from no
    // script at all. The source is closed after the script once no window can
    // supply more input (set_display_interactive).
    std::string display_input;
    bool display_input_given = false;
    std::string dialog_filter = "*.kr32;*.c;*.cpp;*.cc;*.cxx";
    FileDialogCallback file_dialog;
    // The legacy SYS 33 fallback and the new descriptor 1/2 stdio path echo to
    // the host only when the CLI runner opts in. Debugger sessions, DAP and
    // other Host users keep their host streams quiet.
    bool echo_console = false;
    bool mirror_stdio = false;
    // Read a line from stdin when the guest asks for a character and the scripted
    // input is exhausted. The console is then interactive; stderr stays the
    // host's diagnostics stream.
    bool console = false;
};

class Host {
public:
    explicit Host(HostOptions options = {});

    void install(core::Machine& machine);
    void reset();
    void set_file_dialog(FileDialogCallback callback) {
        options_.file_dialog = std::move(callback);
    }
    [[nodiscard]] bool handle(core::Machine& machine, std::uint32_t vector);

    [[nodiscard]] const std::string& console() const { return console_; }
    void clear_console() { console_.clear(); }
    void set_input(std::string input) { input_ = std::move(input); }
    [[nodiscard]] const std::string& last_error() const { return last_error_; }

    // The common display device (SYS 60). The machine's boot path owns the
    // screen: the host marshals the command block, keeps the grid, cursor, line
    // editor and input queues, and the front end renders the cells and forwards
    // window input. A display command is a host service, so this device is not
    // part of the MMIO DeviceBus.
    [[nodiscard]] krcm::display::TextDisplay& display() noexcept { return display_; }
    [[nodiscard]] const krcm::display::TextDisplay& display() const noexcept {
        return display_;
    }
    // True once a platform window can supply input: the scripted source is then
    // left open after `display_input` runs out. False (the default) closes it, so
    // a headless run reports DISPLAY_END_OF_INPUT instead of waiting forever.
    void set_display_interactive(bool interactive) noexcept {
        display_interactive_ = interactive;
    }

private:
    struct File {
        std::fstream stream;
        std::string path;
        bool readable = false;
        bool writable = false;
    };

    [[nodiscard]] std::string resolve(const std::string& path, bool write, bool& ok,
                                      std::uint32_t& error);
    [[nodiscard]] int open(const std::string& path, std::uint32_t flags, bool& ok,
                           std::uint32_t& error);
    [[nodiscard]] bool read(std::uint32_t fd,
                            core::Machine& machine,
                            std::uint32_t address,
                            std::uint32_t count,
                            std::uint32_t& result);
    [[nodiscard]] bool write(std::uint32_t fd,
                             core::Machine& machine,
                             std::uint32_t address,
                             std::uint32_t count,
                             std::uint32_t& result);
    [[nodiscard]] bool seek(std::uint32_t fd, std::int32_t offset, std::uint32_t whence,
                            std::uint32_t& result);
    [[nodiscard]] bool read_guest_string(core::Machine& machine,
                                         std::uint32_t address,
                                         std::string& value);
    [[nodiscard]] std::uint32_t random_value();
    [[nodiscard]] std::uint32_t argument_count() const;

    // Executes one SYS 60 command: validates and marshals the canonical 32-bit
    // block, feeds display input when the command polls for it, runs the shared
    // DisplayService, and copies output words back.
    void handle_display(core::Machine& machine);
    // Queues the next line of the scripted display input. Called before a
    // READ_LINE/GET_KEY command runs: a line command waits until its poll armed
    // the editor; once the script is exhausted (and no window is open) the source
    // is closed so the guest observes DISPLAY_END_OF_INPUT.
    void refill_display_input(bool line_command);

    HostOptions options_;
    std::string root_;
    std::string cwd_;
    std::map<int, std::shared_ptr<File>> files_;
    int next_fd_ = 3;
    std::string console_;
    std::string input_;
    std::set<std::string> authorized_paths_;
    std::string last_error_;
    std::uint32_t random_state_ = 0x4B523332U;
    std::uint64_t bytes_written_ = 0;
    krcm::display::TextDisplay display_;
    std::string display_input_;
    std::size_t display_position_ = 0;
    bool display_input_given_ = false;
    bool display_interactive_ = false;
};

} // namespace kr32::vm
