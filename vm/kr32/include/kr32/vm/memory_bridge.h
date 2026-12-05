#pragma once

#include <cstdint>

#include "kr32/core/machine.h"

namespace kr32::vm {

// Executes one SYS 61 family memory hypercall (krcm/docs/memory-abi.md): R0 is
// the address of the six-word request block, R1 its exact byte length, and the
// result in R0 is the byte count or a negative status.
//
// The block fields are target-sized words (32-bit on kr32). The block is read
// and the operation performed through the machine's translation in the mode the
// SYSCALL was issued in, so user-mode ranges are validated against user page
// tables and a kernel-mode call against kernel memory. The block length,
// operation, element size and both guest ranges are validated before any byte
// changes; a rejected request returns -EINVAL (bad block shape) or -EFAULT
// (unreachable range) and changes nothing.
//
// The work itself is the shared host implementation: identity-mapped RAM goes
// through krcm::memory::copy_bytes/fill_bytes in one host call, and a paged
// range that is not physically contiguous falls back to the machine's validated
// per-byte access. This is the one implementation, shared by the `kr32 vm` host
// and the `kr32 dbg` adapter.
std::int32_t dispatch_memory(core::Machine& machine);

}  // namespace kr32::vm
