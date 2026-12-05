#pragma once

#include <cstdint>

#include "kr32/core/machine.h"

#include <krcm/display/text_display.h>

namespace kr32::vm {

// Executes one SYS 60 display call with the family's canonical 32-bit block
// (docs/display-abi.md, vm/kr32/docs/display-abi.md): R0 is the command and then
// the status/result, R1 is the canonical block address, R2 is its byte length.
//
// The block and the strings/lines in it are read and written through the
// machine's translation in the mode the SYSCALL was issued in, so a user-mode
// guest buffer is validated as user memory and a kernel-mode call as kernel
// memory; a bad address is DISPLAY_BAD_ARGUMENT (-1), never a fault. A known
// command that carries a block must name its exact byte length and a mapped,
// writable range; a command with no block ignores the block registers, and an
// unknown command is answered -3 by the shared service.
//
// This is the one marshalling implementation, shared by the `kr32 vm` host and
// the `kr32 dbg` adapter, so both modes answer the same block lengths, statuses
// and results. Input refill is the caller's policy: it happens before the call,
// in the host that scripts input.
std::int32_t dispatch_display(core::Machine& machine,
                              krcm::display::TextDisplay& display);

}  // namespace kr32::vm
