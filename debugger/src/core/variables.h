#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "krdbg/debug_info.h"
#include "krdbg/target.h"

namespace krdbg::detail {

// Reads the bytes that back a variable at the current stop. A FrameOffset is
// resolved against frame_base, an Absolute location against its address, and a
// Register against the target's value width and byte order. An
// IndirectFrameOffset reads a pointer of the target's width at
// frame_base + offset and then the object it addresses; a zero pointer means the
// slot has not been written yet, so it returns false rather than reading address
// zero. Returns false when the location is None, the size is unusable, or the
// memory is unreadable.
bool read_variable_storage(const IDebugTarget& target, std::uint64_t frame_base,
                           const VariableInfo& variable,
                           std::vector<std::uint8_t>& out);

// The same read for a location resolved at the current PC (a live-range
// register, or the declared home), so a view does not have to rebuild a
// VariableInfo. `size` is the variable's byte size; 0 means the register's
// natural width.
bool read_variable_storage(const IDebugTarget& target, std::uint64_t frame_base,
                           const Location& location, std::uint32_t size,
                           std::vector<std::uint8_t>& out);

// Resolves a location to the address of the object it names. A register
// location resolves to the register value (the address of a pointer in a
// register, or a struct whose address was promoted), and an indirect slot is
// read through. Returns false when no address can be named.
bool resolve_storage_address(const IDebugTarget& target,
                             std::uint64_t frame_base,
                             const Location& location,
                             std::uint64_t& address);

// True for the 8-bit types a C string is stored in. KDBG names the compiler's
// builtin types (`i8`, `u8`), so `char`, `signed char` and `uint8_t` share the
// width; the display treats an 8-bit pointer as text rather than guessing a
// signedness the debug payload does not carry.
bool is_char_like(const TypeInfo* type);

// Reads a NUL-terminated string from `address` for display, capped at `limit`
// bytes. Non-printable bytes are escaped; an unreadable first byte returns an
// empty string.
std::string read_c_string(const IDebugTarget& target, std::uint64_t address,
                          std::size_t limit = 64);

// The display form of a register location: "register: R9" for a general
// register, "register: F2" for a floating-point register, and the raw group and
// index for a group with no letter. The surface shows this string; the group
// names and the R/F letters stay in the core so krdbg_ui has no VM register
// naming.
std::string register_label(const Location& location);

// Formats one scalar. Pointers are hex, float/double use their bit pattern,
// enums prefer a matching enumerator, and integers are signed unless the type
// name says otherwise.
std::string format_scalar(const TypeInfo* type, std::span<const std::uint8_t> bytes,
                          bool little_endian);

// Expands one aggregate level from `storage`. A struct or union member reports
// has_children and "{...}"; an array reports "[N]". A member that does not fit
// in the storage reports "?".
std::vector<MemberView> expand_members(const DebugInfo& info, TypeId type_id,
                                       std::span<const std::uint8_t> storage,
                                       bool little_endian);

} // namespace krdbg::detail
