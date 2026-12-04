# Memory-usage model, the State MEMORY group and the Memory MAP view

The debugger answers "how much memory is there, and how much is in use" for the
loaded program. The shared model lives in `debugger/include/krdbg/target.h` and
never includes a VM header; each VM adapter fills it from its image and machine
constants; the State panel draws a compact summary and the Memory pane's MAP
view draws the same spans with their address ranges. A headless dump exposes the
summary text so tests assert the numbers without reading pixels.

## Types

```cpp
enum class MemoryRole { Code, Data, Stack, Heap, Other };

struct MemorySpan {
    MemoryRole role;      // what the span is for, not its protection
    std::string name;     // display name: "code", "ram", "user RAM"
    std::uint64_t base;   // first address
    std::uint64_t reserved;  // bytes the machine fixes for the span
    std::uint64_t used;   // bytes the program occupies; valid when used_known
    bool used_known;
};

struct StackUsage {
    std::uint64_t base;   // low bound; 0 with top == 0 means "no stack reported"
    std::uint64_t top;    // one past the highest byte
    std::uint64_t current;   // used bytes now (top - SP)
    std::uint64_t peak;      // valid when peak_known
    bool peak_known;
    bool known() const;   // top > base
};
```

`IDebugTarget::memory_usage()` and `IDebugTarget::stack_usage()` are optional
virtual methods. `IDebugTarget::read_stack_pointer()` reads the register the
layout marks with `RegisterRole::Sp` for the selected context, so the stack
occupancy follows the selected context rather than a cached PC.

Two rules keep the display honest:

- **Unknown is not empty.** A measurement the target cannot make has its
  `*_known` flag false; the renderer prints `?`. It never prints a fabricated
  zero for an unmeasured figure.
- **The peak is its own measurement.** No machine exposes a high-water mark, so
  `peak_known` is false and the stack row prints `peak ?`. A machine that gains
  a high-water register sets the flag; until then stack-high-water and
  heap-occupancy instrumentation stay follow-ups.

## The fallback every target gets

A target that has not been adapted still shows a useful summary. The default
derives it from `TargetLayout::memory` and SP:

1. Classify each `MemoryRegion`:
   - the writable region whose address range holds SP is `Stack`;
   - otherwise an executable region is `Code`;
   - otherwise `Data` (writable data/scratch as well as read-only regions).
2. `reserved` is the region size and `base` its base. `used` is known only for
   the stack span, where it is `region.size - (SP - region.base)`.
3. `stack_usage()` reports the bounds of that same region and `current` from
   SP. `peak` is unknown.

The model assumes a stack that grows toward lower addresses, which is what all
three machines do (kr32's machine stack top is the top of RAM, kr216's reset SP
is `kStackTop`, kr232's is the top of kernel RAM). An adapter with a different
convention, or with a stack outside the layout's regions, overrides both
methods instead of relying on the fallback. The fake target uses the fallback,
so the scene tests exercise it directly:

```
code   0x1000, reserved 0x1000, executable            -> Code,  used unknown
data   0x2000, reserved 0x1000, writable, SP 0x2100   -> Stack, used 0xF00
scratch 0x3000, reserved 0x1000, writable             -> Data,  used unknown
```

## Adapter spans

Each adapter groups the loaded image's allocated sections by kind, then appends
the machine windows the program addresses. Section spans report `used` as the
bytes the loader placed in the span and `reserved` as the address range the
image fixes, so a gap between two sections of one kind reads as unused rather
than being counted twice.

- **kr32** (`vm/kr32/src/adapter/kr32_adapter.cpp`): image sections grouped as
  `code` (executable), `rodata` (read-only), `data` (writable), `bss`
  (a `SectionType::Bss` section; the kr32 backend puts zero-initialized globals
  in `.data`, so the committed fixtures have no BSS span). Under KR32OS the
  kernel and BIOS images are labelled (`kernel code`, `bios code`, ...). The
  stack is the machine stack window: the first RAM byte to the machine stack
  top for a standalone image, the kernel stack above the loaded kernel image,
  or the guarded user stack window when SP is in user RAM. Under KR32OS a
  `heap` span reports the kernel bump-heap range with its occupancy unknown,
  and `framebuffer`/`mmio` report the device windows with no used count.
- **kr216** (`vm/kr216/src/adapter/kr216_adapter.cpp`): image sections grouped
  as `code` (the `.reset` section is read-only by flag but holds the boot
  entry, so it counts as code), `rodata`, `data`, `bss`; the stack window
  between the end of the null page and the reset SP; the 128-byte `mmio`
  register page. A fresh image has SP at the window top, an empty stack rather
  than an unmeasured one.
- **kr232** (`vm/kr232/src/adapter/kr232_adapter.cpp`): the `K232` container's
  section records grouped as `code` (executable or `Text`; the `.reset` record
  counts as code), `rodata`, `data`, `bss` (a record of BSS kind). A kernel
  session labels both images (`kernel code`, `user code`, ...). The stack row
  reports the window the selected context's SP is in: the kernel stack from the
  first RAM byte to the reset SP, or the user stack across user RAM once SP is
  in user RAM. `framebuffer` and `mmio` report the device windows.

Only the kr216 backend emits a `.bss` section. The kr32 backend writes
zero-initialized globals into `.data`, and the kr232 assembler has no `.bss`
directive, so their committed fixtures report a `data` span and never a
fabricated `bss` row. The adapters classify a BSS-typed section when one is
present.

Loaded values from the committed fixtures (hex, `used/reserved`):

| Span | `m3.kr32` | `session.kr216` | `session.kr232` |
|---|---|---|---|
| code | 26C/26C | 25E/35F | 523/61F |
| rodata | — | 4/4 | — |
| data | 2C/2C | 2/2 | 4/4 |
| bss | — | 4/4 | — |
| stack | 10/8000000 | 0/FDF0 | 0/7FFFF00 |
| framebuffer | ?/2000000 | — | ?/2000000 |
| mmio | ?/F0000 | ?/80 | ?/F0000 |

The KR32OS pair adds `kernel code`, `kernel data`, `bios code`, a `heap` span
and the kernel/user stack windows; the kr232 kernel+program pair adds
`kernel code`, `kernel data`, `user code` and `user data`.

## The State panel MEMORY group

The State panel closes with a compact `MEMORY` group, one row per span:

```
<name>  <used>/<reserved>[ peak <peak>]
```

Byte counts are hexadecimal with no `0x` and no zero padding, so a 4 KiB span
reads as `1000` on every address width. `?` takes the place of an unknown `used`
count; the `peak` suffix exists only on a `Stack` row and is `?` until the
machine reports a high-water mark. The fallback above renders:

```
MEMORY
code  ?/1000
data  F00/1000 peak ?
scratch  ?/1000
```

An adapter that reports a stack but does not list it among its spans still gets
a synthesized `stack  <current>/<reserved> peak <peak|?>` row, so the stack
summary is never silently missing. A loaded target whose summary is entirely
empty renders `(no memory map)`; an empty scene renders `(no target)`.

The group is appended after the register groups. The State panel scrolls when
its content is taller than the panel (its scrollbar shows that), so the group is
reachable at every window size; on machines whose register groups fill the
1440x900 baseline (kr32 standalone is the case today) it sits below the fold
until the panel is scrolled. The Memory pane's MAP view below is the
always-visible detail view and carries the address ranges the compact group
does not.

## The Memory pane MAP view

The Memory pane header carries a `MAP`/`HEX` switch clear of the address
editor and the scrollbar. The label names the view the button opens: `MAP`
while the hexadecimal dump is shown, `HEX` while the map is shown. The MAP view
replaces the dump body with one row per span:

```
<name>  <used>/<reserved>[ peak <peak>]  <base>-<end>
```

The name column is padded to the widest span so the ranges line up, and the
used/reserved counts come before the range so a narrow window clips the range
rather than the numbers. The same unknown markers apply: `?` for an unmeasured
used count and `peak ?` for an untracked high-water mark. The MAP view uses the
pane's compact row height and its own scrollbar; the address editor belongs to
the hexadecimal dump and is hidden while the map is shown. Switching to `HEX`
returns to the dump at the same address, and switching back resets the map
scroll to the top, because the span list is short and starts at the lowest
span.

The exact MAP text is available without a window:
`DebuggerSurface::memory_map_text()` returns one row per line, and
`DebuggerSurface::memory_map_visible()` reports the active view. Scene tests use
these to assert spans, ranges and markers without reading pixels.

## Headless

`DebuggerSurface::memory_summary_text()` returns the State group's heading and
rows newline-separated; `krdbg_demo --headless --dump memory` prints it. The
renderer and the dump share one implementation in `debugger/src/ui/surface.cpp`,
so the panel and the text cannot drift. The CTest rows
`krdbg_kr32_memory_dump`, `krdbg_kr216_memory_dump` and
`krdbg_kr232_memory_dump` run the demo on a committed fixture and compare the
printed block with `debugger/goldens/memory-kr32.txt`,
`memory-kr216.txt` and `memory-kr232.txt`.

## Rendering and goldens

The `MEMORY` group changes the State panel of every loaded scene, and the
`MAP`/`HEX` switch changes the Memory panel header of every scene including the
empty one. The UI frame hashes are refreshed in one reviewed run with
`KRDBG_UPDATE_GOLDENS=1` from the `debugger` directory. Windows and Linux
rasterize the same fonts and produce the same UI hashes; only the kr232
breakpoint and variables goldens carry a platform-specific source path and are
recorded per platform.

## Follow-ups

- **Peak stack.** No machine tracks a stack high-water mark. When one does, its
  adapter sets `StackUsage::peak_known` and the row prints the peak instead of
  `peak ?`.
- **Heap occupancy.** The kr32 OS heap window's used bytes are guest state the
  debugger cannot read reliably, so its row keeps `?` until the kernel publishes
  a heap pointer the adapter can read.
