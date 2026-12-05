# Family memory hypercall

The three VMs expose one guest libc shape for `memcpy`, `memmove` and `memset`.
Each function builds the same six-word request and makes one host hypercall. The
host validates the request and performs the operation with its own optimized C
library; guest instruction loops are not used. The guest-side source is
`krc/targets/common/runtime/memory.inc`.

## Request block

Fields are target-sized `unsigned int` words: 32-bit on kr32/kr232, 16-bit on
kr216. The guest passes the block address and its exact byte length.

| Word | Field | Meaning |
|---:|---|---|
| 0 | `operation` | `0` copy, `1` move, `2` fill |
| 1 | `destination` | guest address |
| 2 | `source` | guest address; unused by fill |
| 3 | `count` | byte count |
| 4 | `value` | fill pattern; unused by copy/move |
| 5 | `element_size` | fill unit: 1, 2, or 4; ignored by copy/move |

The host validates the block length, operation, element size and both guest
ranges before changing memory. A rejected request changes nothing.

## Hypercall registers

The hypercall number is **SYS 6** on kr216/kr232 and **SYS 61** on kr32 (kr32's ISA reserves vectors below 32 for traps).

| VM | Block address | Block length | Result |
|---|---|---|---|
| kr32 | `R0` | `R1` | `R0` (SYS 61) |
| kr216 | `R2` (with `R7 = 6`) | `R3` | `R2` |
| kr232 | `R2` (with `R7 = 6`) | `R3` | `R2` |

Success returns the byte count. A bad block or range returns a negative status;
the libc wrappers return their destination as the C standard requires.

## Guest libc

`memory.inc` defines `memcpy`, `memmove` and `memset` once per runtime. Each
target supplies only its `__krc_memory_request` trampoline. Copy and
move are the same host `memmove` operation; fill is the host fill operation.
This keeps the libc shape identical on kr32, kr216 and kr232 and leaves room for
the host implementation to become the single optimized libc later.
