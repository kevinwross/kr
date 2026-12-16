# Common runtime

Portable C runtime pieces shared by the KR targets:

- `memory.inc` — `memcpy`, `memmove` and `memset` over the family SYS 6
  hypercall; each target's `libc` supplies the `__krc_memory_request`
  trampoline.
- `heap.inc` — the shared heap used by KR32, KR216 and KR232: an address-ordered
  single-linked first-fit free list with splitting, both-side coalescing and top
  absorption, plus `_heapwalk` and the `calloc` threshold that clears blocks over
  32 bytes with `memset`. The including runtime defines `KRC_HEAP_ALIGNMENT`,
  `KRC_HEAP_SIZE_TYPE` and the linker `__heap_start`/`__heap_end` bounds.
