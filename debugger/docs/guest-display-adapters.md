# The shared guest display adapter

All three machines serve the same guest display device: a
`krcm::display::TextDisplay` owned by the machine, behind the shared display ABI
(`krcm/docs/display-abi.md`). The debugger's device surface only knows
`krdbg::ITextDisplay` (`debugger/include/krdbg/target.h`) and never includes a VM
header. The bridge between those two facts is one shared class,
`krdbg::GuestTextDisplay`, in `debugger/include/krdbg/guest_display.h`, plus the
per-machine bindings in `vm/<machine>/src/adapter/`.

## Why it is shared

Before the unification each adapter carried its own near-identical wrapper
(`Kr32TextDisplay`, `Kr216TextDisplay`, `Kr232TextDisplay`): the same
cell-grid snapshot, the same key/text/click forwards, the same resize and
`grid_locked` code. The copies had already drifted:

- kr32 validated `send_key`/`send_click` against the device's 16-bit field;
  kr216 and kr232 cast to `std::uint16_t` and silently wrapped an out-of-range
  key or click instead of refusing it.
- Only kr232 mirrored printable keys into the machine's keyboard page, a second
  input model a framebuffer guest reads.
- The three copies had three different amounts of device-lifetime care.

One implementation with one validation rule is the family behaviour
(AGENTS.md: a gap that exists because one VM drifted is closed toward the
family), and a shared wrapper cannot drift again without a compile error.

## What the shared class owns

`krdbg::GuestTextDisplay` implements all of `ITextDisplay`:

| Operation | Shared rule |
|---|---|
| `frame()` | snapshots the whole cell grid (code + foreground + background) and the cursor into a stable buffer, because the interface keeps the cells until the next call while the machine keeps rewriting the live grid |
| `send_key()` | refuses a key outside `0..0xFFFF`; otherwise queues the 16-bit code as the device key/control code |
| `send_text()` | queues every byte through the device's text conversion (line feeds act as Enter, carriage returns are dropped) |
| `send_click()` | refuses a negative or wider-than-16-bit row/column; otherwise queues the cell coordinate and button mask |
| `resize_grid()` | refuses a non-positive or wider-than-16-bit grid; otherwise applies the device's single `valid_geometry`/`set_grid` rule with the host lock bit clear |
| `grid_locked()` | forwards the device's guest-owned lock bit |
| `name()` | the interface default, `DISPLAY` |

The wrapper does not reinterpret cells, colours or keys: the device stores
XRGB8888 and 16-bit cell codes, so the snapshot copies them verbatim. A
machine's palette is machine state, not an adapter decision.

## What each adapter supplies

The device belongs to the machine, so only the adapter knows how to reach it.
Each binding is a few lines:

- **kr32** — the adapter owns the display (`krcm::display::TextDisplay
  display_` in `Kr32Target`, the same host state `kr32 vm` uses), so
  `text_display()` returns `std::make_unique<GuestTextDisplay>(display_)`.
  There is no second input model.
- **kr216** — `Machine::display()` is a stable member, so `text_display()`
  returns `std::make_unique<GuestTextDisplay>(machine_.display())`. There is no
  second input model.
- **kr232** — the machine replaces its display object when a committed mode
  changes the grid (`Devices::terminal_sync_geometry()` re-emplaces it), so the
  binding hands the wrapper a per-call accessor that re-resolves
  `machine.display()` instead of a reference that could outlive the object.
  `Kr232TextDisplay` also overrides the shared `key_observed()` hook to mirror a
  printable key (below 256) into the keyboard page, because a framebuffer guest
  polls that page rather than the terminal queue. The shared class validates the
  key and does the terminal forward first, so the mirror cannot disagree with
  what the terminal received.

`key_observed()` is the only VM-specific display hook. It is called once per
accepted key, after the terminal queue received it.

For all three targets, guest stdio written through `putchar`/`printf` reaches
this DISPLAY terminal page. kr216 and kr232's runtime `putchar` writes their
machine text display; kr32's SYS 33 host and adapter paths write the same
`TextDisplay` that `text_display()` exposes. The COM/serial port is a
separate stream and carries no stdio output.

## What deliberately stays VM-specific

These are machine facts, not copies of the display family:

- **Console/serial.** `Kr216ComPort`, `Kr232ComPort` and kr32's `IComPort`
  implementation on `Kr32Target` read and write three different machines' byte
  ports and status words. A serial port is not the text display.
- **Video.** Only kr232 has a framebuffer device (`Kr232Video`); kr32 exposes its
  framebuffer device in OS mode; kr216 has none. `ITextDisplay` is independent
  of `IVideoSource` by design.
- **Registers, layout, memory spans, unwinding, stepping, loaders.** Each
  machine's adapter names its own ISA and container format; nothing in the
  display bridge touches them.
- **The machine's display geometry policy.** The wrapper forwards whatever grid
  the device reports; the default 30x80 grid and a committed-mode geometry are
  the machine's decisions.

So the adapters still own their machine; they no longer own three copies of
the display bridge.

## The parity test

`debugger/tests/adapter_display_parity.h` holds one scripted transcript of the
public `ITextDisplay` surface and one literal expected transcript. Each adapter
suite registers `<machine>_adapter_display_parity_with_the_family`
(`kr32_adapter_display_parity_with_the_family`, `kr216_…`, `kr232_…`), loads its
own fixture and compares its adapter's transcript to the same literal.

The transcript covers frame geometry/cursor/cell count, blank-cell count,
`name()`, `grid_locked()`, key range boundaries, text input, click range
boundaries, that queued input does not draw without an armed line editor, and
valid/invalid grid resizes with the resulting frame geometry. Colours are left
out on purpose: kr232's palette is machine state, and the existing per-adapter
tests already assert each machine's own default colours.

The test header includes only `krdbg/target.h`, so it cannot accidentally depend
on one machine's headers; the parity claim is about behaviour through the public
interface.

## Rules for a future adapter

- Do not add a second `ITextDisplay` implementation. Bind the shared class, or
  derive from it only to override `key_observed()` for a machine that has input
  the terminal queue does not reach.
- New display behaviour (a new field, a new validation) goes into the shared
  wrapper and the parity transcript, never into one adapter.
- Machine-specific device access stays in the adapter: the shared header takes
  no VM type.
