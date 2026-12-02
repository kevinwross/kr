# Presenter and display terms

This file explains the vocabulary used for the kr232 display (and the same terms
appear for every VM that has a display device). The words overlap across layers, so
the first rule is that a **guest-visible device** and a **host presentation** are
different things with different owners.

| Layer | Owner | Defined by |
|---|---|---|
| Guest-visible device model | each VM repository (kr232, kr216, …) | [kr232-devices.md](../../../kr232/kr232-devices.md) §5 (framebuffer) and §7 (terminal); [display-abi.md](../../docs/display-abi.md) |
| Host presentation | `krc-presenter` in this repository | [presenter.md](../../docs/presenter.md), [ADR 0074](../../docs/decisions/0074-vm-host-surfaces.md) |
| CLI spelling of both | `krvm surface 1` | [vm-cli.md](../../docs/vm-cli.md) |

## The two layers

- **Guest device model.** The guest writes MMIO registers and VRAM; the VM decides
  what is on screen. The host may display it, but it cannot change what the guest
  asked for.
- **Host presentation (`krcm::presenter`).** The host reads the VM's device state and
  puts pixels on a window. It owns the window, the event loop, the font, the
  screenshot and the dirty-cell diff. It knows nothing about guest registers.

## Guest-side terms

| Term | Meaning for kr232 |
|---|---|
| **Framebuffer aperture** | 32 MiB of VRAM at `0xFC000000`–`0xFDFFFFFF`. Not registers: plain memory the guest can write at any width and alignment. |
| **XRGB8888** | The pixel format: one little-endian 32-bit word `0x00RRGGBB` per pixel; the top byte is ignored and the pixel is presented opaque. |
| **Stride** | Bytes per row (`WIDTH*4` by default); lets a surface use padding. |
| **FRONT / BACK** | Byte offsets into the aperture. The guest draws into `BACK`; `FRONT` refers to the displayed surface. |
| **FLIP** | The only screen transition. Writing bit 0 validates width/height/stride/format/offsets; on success the current bundle becomes the **committed frame**, `FRONT`/`BACK` swap and `FRAME` increments. |
| **Committed frame** | The snapshot `{enabled, WIDTH, HEIGHT, STRIDE, FORMAT, BACK}` captured at the last successful `FLIP` — exactly what the host is allowed to display. Registers written afterwards do not change the screen until the next flip. "Committed" means the guest asked for this frame and the device accepted it. |
| **FRAME** | Read-only counter of successful commits. The host uses it to tell whether the frame changed. |
| **MODE_OK / FLIP_ERROR** | `STATUS` bits telling the guest whether the current registers would flip, and whether the last flip failed (sticky, write-1-to-clear). |
| **Terminal page** | Page 8, a host-rendered **text console**: character grid, cursor and 16-colour palette are host state (`krcm::display`'s `TextDisplay`). The guest writes characters through the display device and never reads the grid back. |
| **Console page** | Page 2 — a separate debug serial stream. "Console" and "terminal" are not synonyms: `putchar`, `printf` and `getchar` reach the display/terminal; the console page carries debug output and does not mirror the terminal. |

A kr232 guest therefore has two possible visual contents: a **framebuffer** it drew
itself, or a **text terminal** grid the device maintains for it.

## Host-side presentation terms

| Term | Meaning |
|---|---|
| **`krcm::display`** | The shared *device semantics* library: `TextDisplay`, `Surface` (an XRGB8888 pixel buffer), `GlyphSource`. No window, no font. See [display-abi.md](../../docs/display-abi.md). |
| **`krcm::presenter`** | The shared *host* library: window, event loop, font, dirty-cell text diff, aspect fit, screenshot. This is the front-end infrastructure. |
| **Backend** | The platform surface the presenter uses: **Win32** (Windows), **SDL2** (Linux), **Null** (no window, deterministic offscreen). `auto` means whichever backend the package was built with. |
| **Null backend vs headless** | **Null is a backend**: it draws to an offscreen image with no window. **Headless is a mode**: the run expects no window. `--display=null` selects the null backend; `--display=headless` is the same mode under the other name. |
| **FrameView / FrameAccessor** | A non-owning, read-only view of one committed frame (`width`, `height`, `stride`, pixel bytes). The presenter reads it; it does not copy the VM's framebuffer into a `Surface`. |
| **Surface** | `krcm::display`'s pixel buffer. Used internally for composing text cells (background, then glyph blended in); it is not where the VM's framebuffer lives. |
| **Content** | What the presenter is showing: `of_frame(...)` (the committed framebuffer) or `of_text(...)` (the terminal `TextDisplay`). |
| **GlyphSource / font** | The presenter owns the font — the OFL subset, its licence and provenance ship with `krc-presenter` — and rasterises 8×16 cells. VM repositories carry no font. |
| **Cell / dirty-cell diff** | A text cell is one character position (glyph, colours, cursor state). The diff repaints only cells whose content changed. |
| **Presentation** | The last image the presenter painted. Its size, bytes and **presentation hash** are the host's evidence. |
| **Frame/dirty gating** | The presenter repaints only when the committed frame number changes or the text snapshot differs. This is what keeps polling, hashes and screenshots deterministic. |
| **Aspect fit / letterbox** | Scaling the native presentation size into the window without stretching. |
| **PPM (P6)** | The binary image format written by `--screenshot`: the last presented image, not the guest's raw VRAM. |

## CLI terms (the `--display` group)

| Option | Meaning |
|---|---|
| `--display=auto` | Present using the compiled backend (Win32/SDL2); still a window. |
| `--display=window` | Require a real platform window; the default. |
| `--display=headless`, `--display=null` | Use the null backend: no window, still screenshot- and hash-capable. |
| `--display-source=auto` | Show the committed frame once the guest has flipped; the terminal grid before that. |
| `--display-source=framebuffer` | Only the committed frame; nothing before the first successful flip. |
| `--display-source=text` | Only the terminal grid, rendered with the presenter's font. |
| `--screenshot PATH` | Write the last presented image as a binary P6 PPM. Without `--display`, it implies headless. |

## The two hashes

- **`--kr232.frame-hash`** — a hash of the **committed frame** (the committed surface
  plus the enabled bit and geometry). This is guest/machine evidence: did the VM
  commit the pixels we expect?
- **`--kr232.transcript`** — the terminal text dump, for text programs.
- **Presentation hash / screenshot** — a hash or PPM of the **last presented image**
  after the host renderer, so it includes what the renderer adds: font, colours,
  cursor and the chosen source. This is host evidence: did the presenter show the
  right thing?

That is why tests pin both: the frame hash proves the guest drew correctly; the
presentation hash proves the host rendered that correctly, including that the text and
framebuffer paths agree across Windows and Linux.

## The pipeline in one line

Guest writes VRAM or the terminal → `FLIP` commits `{geometry, BACK}` and bumps
`FRAME` → kr232's `DisplayHost` adapts the committed frame into a **FrameView** (or
the terminal into a **TextDisplay**) → `krcm::presenter` paints it through the
Win32/SDL2/**null** backend → window, presentation hash or PPM. `--display` chooses
the backend; `--display-source` chooses frame vs text; the guest contract never
changes.

Shorter version: **"committed frame" is guest-side truth, "presentation" is host-side
rendering, "null" is a backend, and "headless" is the mode that uses it.**
