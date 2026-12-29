# Common runtime

Portable C runtime pieces shared by the KR targets:

- `memory.inc` — `memcpy`, `memmove` and `memset` over the family SYS 6
  hypercall; each target's `libc` supplies the `__krc_memory_request`
  trampoline.
- `heap.inc` — the shared heap used by KR32, KR216 and KR232 (ADR 0083): an
  unordered doubly-linked free list with a physical-predecessor pointer in each
  allocated block, O(1) `free` with immediate coalescing and top absorption,
  lowest-address first-fit `malloc` with splitting (O(n) over free blocks),
  in-place `realloc`, `_heapwalk`, and the `calloc` threshold that clears blocks
  over 32 bytes with `memset`. Moving compaction is not performed: live block
  addresses may be held anywhere in C, so coalescing, top reclamation and
  in-place realloc are the safe design. The including runtime defines
  `KRC_HEAP_ALIGNMENT`, `KRC_HEAP_SIZE_TYPE` and the linker
  `__heap_start`/`__heap_end` bounds.
