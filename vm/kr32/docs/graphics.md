# Graphics and console API

**Status:** implemented for KR32OS, with one unused header. The graphics command
device (page 9) and the host terminal (page 8) are implemented; the user-side
`gfx_*` wrappers are in `kr32os/libc/gfx.c`, and the tracked guest headers under
`include/kr32/` are the declarations the OS build and the test images use.
`<kr32/display.h>`'s `sys_display_present` is declared but has no
implementation; the shipped surface API is `gfx_create`/`gfx_present` (§3.2).

**Implementation model.** Drawing runs in the **host**, through the graphics
command device (page 9, [terminal.md](terminal.md) §3.1), and the console is the
host terminal (page 8). The functions in this document are the guest-facing
wrappers; they submit commands and never rasterise, so the guest cost is one
command per call rather than a pixel loop.

**Owner:** this document owns the guest API; the device contract is
[terminal.md](terminal.md) and [devices.md](devices.md). The headers are tracked
in this repository and compiled by krc for the OS build (section 8).

## 1. Who the API is for

Three audiences, in order of arrival:

1. **KR32OS itself.** The console API (`con_*`) and the shell are the first
   client; text and simple drawing go through the host.
   They need text, colors, a cursor, and flips. No allocation, no user
   pointers, no blocking.
2. **Kernel and driver code.** Splash screens, panic screens, simple demos.
   Same primitives, direct framebuffer access.
3. **User programs.** Eventually a graphical program that draws and gets
   keyboard input. It runs in its own address space and must not be able to
   scribble over the rest of the screen.

The API is layered so the same drawing code serves all three:

```text
        user program                kernel
             |                        |
      kr32/gfx.h (drawing)      kr32/gfx.h (drawing)
             |                        |
   gfx subsystem + syscall 70      kr32/fb.h (device)
             |                        |
             +-------- VRAM ----------+
```

`kr32/gfx.h` is pure memory manipulation: it takes a `gfx_surface` and never
talks to a device, allocates, or blocks. That is what makes it identical in
kernel and user mode, and testable on the host.

## 2. Pixel and surface conventions

- A pixel is a 32-bit word `0x00RRGGBB` (XRGB8888), the format defined in
  [display.md](display.md) section 5.4.
- A surface is the shipped handle: an offset into VRAM plus geometry and clip.

```c
typedef struct gfx_surface {
    unsigned int offset;  /* byte offset of row 0 inside the framebuffer aperture */
    int width;            /* visible pixels per row */
    int height;           /* visible rows */
    int stride;           /* pixels between rows; >= width */
    int clip_x, clip_y, clip_w, clip_h;  /* current clip rectangle */
} gfx_surface;
```

- The pixels live at `kFramebufferBase + offset + (y * stride + x) * 4`;
  `stride` is in **pixels**, not bytes.
- A freshly created surface has its clip set to `(0, 0, width, height)`.
- Rectangles are half-open: `(x, y, w, h)` covers `x..x+w-1` and `y..y+h-1`.
- Coordinates may be negative; primitives clip and never fault.
- Colors are opaque. There is no alpha and no blending in v1; a future blend
  path gets separate `gfx_blend_*` functions so the fast path stays fast.

Helpers:

```c
#define GFX_RGB(r, g, b) ((uint32_t)(((r) & 0xFF) << 16 | \
                                    ((g) & 0xFF) << 8  | \
                                    ((b) & 0xFF)))

#define GFX_BLACK  0x00000000u
#define GFX_WHITE  0x00FFFFFFu
#define GFX_RED    0x00FF0000u
#define GFX_GREEN  0x0000FF00u
#define GFX_BLUE   0x000000FFu
```

## 3. Surfaces and presentation

### 3.1 Kernel side (`<kr32/fb.h>`)

Device-level, thin, and boring. It exists so callers do not hard-code MMIO
addresses.

```c
typedef struct {
    unsigned int width;
    unsigned int height;
    unsigned int stride_bytes;   /* bytes between rows; note the unit */
    unsigned int format;         /* 1 */
    unsigned int frame;          /* committed-frame counter */
} fb_info;

int           fb_probe(void);              /* 0 if "FBR1" is present, else -ENODEV */
int           fb_mode(int width, int height);  /* 0, -EINVAL, or -ENODEV */
int           fb_info_get(fb_info *out);
unsigned int *fb_back(void);               /* draw here */
unsigned int *fb_front(void);              /* currently displayed */
int           fb_present(void);            /* commit + swap; 0 or -errno */
int           fb_present_rect(int x, int y, int w, int h);  /* dirty-rect hint */
```

`stride_bytes` is named for its unit on purpose: `gfx_surface.stride` above is
in pixels, matching how drawing code indexes rows. They are related by
`stride_bytes == stride * 4`.

`fb_present()` is one `FLIP`: it commits the frame and swaps the surfaces.
When `FRONT == BACK` it is a publish, which is how the console works.

`fb_present_rect` commits the whole frame exactly like `fb_present` and passes
the touched rectangle as a hint. There is no device register for it and no host
channel in v1, so the host copies the whole committed frame (display.md §6.1);
the rectangle costs nothing and is reserved for a later host that uploads a
sub-rectangle with `SDL_UpdateTexture`. It must not be relied on for
performance.

### 3.2 User side (`<kr32/gfx.h>`)

A user program does not write VRAM. It asks the kernel for a VRAM surface and
draws through the command device; the kernel validates and copies the command,
and the host rasterises:

```c
gfx_surface *gfx_create(int width, int height);  /* VRAM-backed handle */
void gfx_destroy(gfx_surface *surface);
int  gfx_present(gfx_surface *surface, int x, int y, int w, int h);
```

These wrappers live in `kr32os/libc/gfx.c`, and `gfx_surface` is the offset-based
handle from §2. Allocation, presentation, and the command block are described in
§3.3.

`<kr32/display.h>` declares `display_surface` and `sys_display_present`, but no
implementation of either exists in the tree and nothing includes the header. The
shipped entry points are the `gfx_*` wrappers above.

The kernel still intercepts `Ctrl-C` and terminates the foreground process, so a
program that stops polling input cannot lock the shell.

### 3.3 Command submission (`sys_gfx`)

User programs cannot write the device registers, so every call submits a
command through syscall 70:

```c
typedef struct {
    unsigned int op;                 /* the page-9 command number */
    unsigned int surface;            /* VRAM byte offset, or 0 for the screen */
    unsigned int surface_width;
    unsigned int surface_height;
    unsigned int surface_stride;     /* pixels per row */
    int clip_x;
    int clip_y;
    int clip_width;
    int clip_height;
    unsigned int args[6];            /* meaning per op; unused entries are zero */
} gfx_command;

int sys_gfx(const gfx_command *command);   /* 0, or -errno */
```

The kernel copies the block from the caller's region, checks the opcode, and
writes `COMMAND` and `ARGS[0..5]` on page 9, then rings the doorbell. It never
reads any other user pointer. The host device clamps every rectangle to the
surface and the clip, so a bad argument cannot escape VRAM.

`DRAW_TEXT` reads characters from VRAM, not from user memory. The kernel copies
the string from the caller into a small VRAM staging region inside the
`DRAW_TEXT` syscall and submits the offset to the device, so the copy and the
draw are atomic. Text length is bounded by the staging size (4 KiB).

`gfx_create` allocates from a kernel VRAM arena: a bump allocator over the
aperture, 4-byte aligned, never reused in v1. `gfx_destroy` is a no-op until the
allocator can reclaim; that is documented rather than hidden.

`gfx_present` copies an off-screen surface to the screen with one strided copy
(`COPY_RECT_STRIDED`) and then issues `FLIP`; presenting the screen surface is a
flip alone. `gfx_pixel`, `gfx_hline`, and `gfx_vline` are one-pixel or one-row
`FILL_RECT` commands.

These vectors are KR32OS kernel syscalls, implemented by
`kr32os/kernel/syscall.c`, not by the host's `vm::Host`: the host services are
vectors 32..43 and 51..59, plus the bulk-memory vectors 77/78
([host.md](host.md)).

The syscall numbers are: `sys_gfx` 70, the surface allocator 71, `input_poll`
72, `input_pending` 73, console control 74 (colour, cursor, clear, present,
hide), `sys_halt` 75, which halts the machine with status 0, and `sys_shutdown`
76, which halts the machine with its argument as the exit status. A program that
calls `sys_shutdown(n)` makes the host process exit with `n`, under `kr32 run`,
`kr32 os`, and `kr32 display` alike; the shell's `exit [status]` command takes the
same path.

Vectors 77/78 (`sys_mem_copy`/`sys_mem_fill`) are host services, not kernel
calls: the host validates the caller's whole virtual range through the emulated
MMU and performs the copy or fill in one operation, so a user program moves a
surface-sized buffer without a guest byte loop.

## 4. Drawing primitives (`<kr32/gfx.h>`)

All functions honor `surface->clip`, clip internally, and never fault.
`color` is an XRGB word. Each call submits the matching graphics command
(`FILL_RECT`, `COPY_RECT`, `DRAW_LINE`, …) and the host rasterises; the guest
loop is one command, not a pixel loop.

```c
void gfx_clear(gfx_surface *s, uint32_t color);
void gfx_pixel(gfx_surface *s, int x, int y, uint32_t color);
void gfx_hline(gfx_surface *s, int x, int y, int w, uint32_t color);
void gfx_vline(gfx_surface *s, int x, int y, int h, uint32_t color);
void gfx_fill_rect(gfx_surface *s, int x, int y, int w, int h, uint32_t color);
void gfx_frame_rect(gfx_surface *s, int x, int y, int w, int h, uint32_t color);
void gfx_line(gfx_surface *s, int x0, int y0, int x1, int y1, uint32_t color);

void gfx_blit(gfx_surface *dst, int dx, int dy,
              const gfx_surface *src, int sx, int sy, int w, int h);
void gfx_blit_keyed(gfx_surface *dst, int dx, int dy,
                    const gfx_surface *src, int sx, int sy, int w, int h,
                    uint32_t key);
```

v1 ships `gfx_blit` (one strided copy). `gfx_blit_keyed`, `gfx_blit_mask`,
`gfx_text_clipped`, and `gfx_text_cell` are deferred until a program needs
them; the command device would need a keyed copy or a mask staging area.

Semantics worth writing down because they cause bugs:

- `w` or `h` <= 0 does nothing.
- `gfx_blit` with overlapping source and destination on the same surface is
  **undefined**; use an off-screen surface. (Documenting this is cheaper than
  guaranteeing memmove semantics that nobody uses.)
- `gfx_blit_keyed` skips source pixels equal to `key`.
- `gfx_blit_mask` treats bit `(x & 7)` of `mask[y*mask_stride + x/8]` as
  opaque; `key` is the transparent source color for masked-off pixels.
- `gfx_line` uses Bresenham and includes both endpoints.
- `gfx_frame_rect` draws the outline inside the rectangle; a width or height of
  1 or 2 degenerates correctly.

Clipping:

```c
void gfx_set_clip(gfx_surface *s, int x, int y, int w, int h);
void gfx_reset_clip(gfx_surface *s);
```

`gfx_set_clip` intersects with the surface bounds; an empty intersection makes
all drawing a no-op.

## 5. Text (`<kr32/gfx.h>`)

```c
int gfx_font_width(void);    /* 10 */
int gfx_font_height(void);   /* 20 */
int gfx_text_width(const char *text);

int gfx_text(gfx_surface *s, int x, int y, const char *text,
             uint32_t fg, uint32_t bg);   /* returns advance in pixels */
```

`gfx_text_clipped` is not in the shipped header; it was planned and is deferred
until a program needs it.

- 10x20 bitmap font, ASCII `0x20..0x7E`; other bytes render as `?`. This is the
  same atlas the terminal uses, so console and graphics text match.
- `bg` equal to the current background is still written; there is no
  transparency in v1. A `gfx_text_cell` variant that draws only the glyph
  pixels can come later.

## 6. Console (`<kr32/cons.h>`)

The console is the **host terminal** ([terminal.md](terminal.md)); the grid,
font, palette, scrollback, and rendering live in the host, and this API is the
guest wrapper over the terminal page. It is the only part of this API the shell
uses.

```c
void con_putc(char character);
void con_puts(const char *text);
void con_write(const char *text, int count);
void con_clear(void);                 /* COMMAND 1 */
void con_set_colors(int fg_index, int bg_index);  /* COLOR; 0..15 */
void con_set_cursor(int visible);                 /* CONTROL bit 0 */
void con_present(void);               /* FLIP */
void con_hide(int hidden);            /* CONTROL bit 1 */
```

`con_init`, `con_shutdown`, `con_printf`, `con_getc`, and `con_readline` are not
in the shipped header: the OS probes the device at boot, and kernel-side input
goes through `<kr32/input.h>`. A program that needs a line reads the keyboard
itself.

Behavior:

- `con_putc` handles `\n`, `\r`, `\b`, `\t`, and `\f` (clear and home) in the
  host, matching the serial console contract so the shell does not branch on
  transport.
- A cell is two bytes in the host: a character plus a 4-bit foreground and
  4-bit background palette index. `con_set_colors` sets the pen for subsequent
  writes; it does not recolour cells already on screen or in the scrollback.
- At the right margin the cursor wraps; at the bottom the host scrolls the grid.
  Neither costs the guest pixel work.
- `con_present` is a flip only.

Console state is host-side and not exposed; tests use the terminal device
directly ([display.md](display.md) §11.4). Scrollback is internal to the host.

## 7. Input (`<kr32/input.h>`)

```c
typedef struct {
    uint8_t ascii;      /* 0 when none */
    uint8_t modifiers;  /* bit0 shift, bit1 ctrl, bit2 alt, bit3 caps */
    uint8_t scancode;   /* KR32 scancode */
    uint8_t type;       /* 0 key down, 1 key up */
} kr32_event;
```

The field order matches the packed device word byte for byte in little endian
(bits 0..7 ASCII, 8..15 modifiers, 16..23 scancode, 24..31 type), so the kernel
can copy a word and cast. Do not reorder the fields.

```c
int input_poll(kr32_event *event);              /* 1 event, 0 none */
int input_pending(void);
```

`input_wait`, `input_key_down`, and `input_char` are deferred and are not in the
shipped header; a program loops on `input_poll` and yields between attempts.

The packed word from the device maps to the struct byte for byte in little
endian, so the kernel can copy a word and cast.

## 8. Headers and the compiler hand-off

The headers are tracked files under `include/kr32/`, read by krc through the
include path the OS build passes. There is no synthesizer and no second embedded
copy: the OS build includes the repository's `include/` directory, and the C and
C++ test images do the same.

| Header | Declares |
| --- | --- |
| `<kr32/fb.h>` | `fb_info`, `fb_probe`, `fb_mode`, `fb_info_get`, `fb_back`, `fb_front`, `fb_present*` |
| `<kr32/display.h>` | `display_surface`, `sys_display_present` (declared, not implemented) |
| `<kr32/gfx.h>` | `gfx_surface`, `gfx_create`, `gfx_destroy`, `gfx_present`, drawing and text functions |
| `<kr32/cons.h>` | `con_putc`, `con_puts`, `con_write`, `con_clear`, `con_set_colors`, `con_set_cursor`, `con_present`, `con_hide` |
| `<kr32/input.h>` | `kr32_event`, `input_poll`, `input_pending` |
| `<kr32/sys.h>` | `KR32_STDIN/STDOUT/STDERR`, `sys_write`, `sys_read`, `sys_getpid`, `sys_yield`, `sys_brk`, `sys_exit`, `sys_halt`, `sys_shutdown`, `sys_mem_copy`, `sys_mem_fill` |

Prefixes stay short: `fb_`, `gfx_`, `con_`, `input_`. The headers are already
scoped by their `<kr32/...>` names, and the freestanding libc exposes
unprefixed names such as `printf` and `malloc`; there is no `kr32_` symbol
prefix.

The header bodies are self-contained: include guards are `#pragma once`, the
declarations use `unsigned int`/`int` rather than `<stdint.h>` types, and no
macro depends on compiler internals. `tests/unit/test_guest_headers.cpp` compiles
them against the krc sysroot.

## 9. Performance contract

The CPU is emulated, so instruction count is the real budget — and the guest
must not rasterise.

- Every primitive is one command; the host clips and rasterises.
- `gfx_fill_rect` of `w*h` costs the guest a handful of register writes, not
  `w*h` stores.
- `gfx_present` is a flip; the host copies the committed frame as before
  (display.md §6.1).
- The terminal does all text work in the host: typing one character costs the
  guest one `DATA` store.
- No drawing call allocates or blocks; the host validates every parameter.

Acceptance criteria: a console keystroke performs no guest pixel loop, and no
`gfx_*` call contains a loop over pixels on the guest side.

## 10. Examples

Console hello (kernel or shell):

```c
#include <kr32/cons.h>

void banner(void) {
    con_set_colors(7, 0);  /* palette indices; see display.md 7.2 */
    con_clear();
    con_puts("KR32OS\n");
    con_puts("type 'help' for commands\n");
    con_present();
}
```

Drawing and presenting:

```c
#include <kr32/cons.h>
#include <kr32/gfx.h>

int main(void) {
    gfx_surface *screen = gfx_create(800, 600);
    if (screen == 0) {
        return 1;
    }
    con_hide(1);                       /* keep the terminal off the frame */
    gfx_clear(screen, 0x00101820U);
    gfx_fill_rect(screen, 40, 40, 320, 200, 0x001F6FB2U);
    gfx_frame_rect(screen, 40, 40, 320, 200, 0x00FFFFFFU);
    gfx_text(screen, 56, 56, "KR32", 0x00FFFFFFU, 0x001F6FB2U);
    gfx_present(screen, 0, 0, 800, 600);
    return 0;
}
```

The examples are `kr32os/user/gfxdemo.c` and `kr32os/user/gfxcheck.c`. The OS
build packs them into the initrd, and they run from the OS shell (`gfxdemo`,
`gfxcheck`). Both hide the console while the frame is on screen, wait in
`sys_read` for a key or a serial byte, then restore the console and return
through the normal exit path, so the shell reports a status instead of the
machine halting. No CTest row currently drives them; the OS rows boot to the
shell.

Animated box with dirty rectangles (user mode):

```c
#include <kr32/gfx.h>
#include <kr32/input.h>

void bounce(void) {
    gfx_surface *s = gfx_create(800, 600);
    int x = 0, y = 0, dx = 3, dy = 2;
    for (;;) {
        int old_x = x, old_y = y;
        if (input_pending()) break;
        x += dx; y += dy;
        if (x < 0 || x > 760) dx = -dx;
        if (y < 0 || y > 560) dy = -dy;
        gfx_fill_rect(s, old_x, old_y, 40, 40, 0x00000000U);
        gfx_fill_rect(s, x, y, 40, 40, 0x00FF0000U);
        gfx_present(s, old_x < x ? old_x : x, old_y < y ? old_y : y,
                    80, 80);
    }
    gfx_destroy(s);
}
```

## 11. What is deliberately not here

- **Retained-mode or scene graphs.** Immediate mode is transparent for
  teaching: what runs is what you see on screen. A widget toolkit can be built
  on these primitives later without changing them.
- **Alpha blending.** Separate functions if it is ever needed.
- **Rounded rectangles, ellipses, gradients.** Straightforward additions with
  their own cost; not first.
- **Font scaling and TTF.** The host font is a fixed 10x20 bitmap atlas; scaling
  and system fonts are out of scope (1x/2x integer scaling can come later).
- **Multiple windows.** One full-screen surface per program until there is a
  compositor and a reason for one.
- **Allocation in the drawing core.** `gfx_create` allocates a VRAM surface
  through the device; drawing calls never allocate.

## 12. Testing

### 12.1 Host unit tests for the device

`tests/unit/test_graphics.cpp` drives the host `GraphicsDevice` directly: the
`ID` word, fill with clipping and colour, copy, line endpoints, text read from
VRAM, flip and the frame counter, strided copy, `SET_SURFACE`, an out-of-range
text pointer, and an unknown command setting the error bit.

`tests/unit/test_terminal.cpp` covers the console: wrapping at 80x30, scroll,
clear, control characters, colours, hide/show, geometry, no-framebuffer
behaviour, and the `ID` word.

### 12.2 Guest and OS tests

- `run_os_fixture` and `run_os_embedded` boot the OS, which initialises the
  terminal, and require the guest to halt with exit 0.
- `ui_headless_os` and `ui_headless_os_files` render the debugger with the OS
  images, which exercises the committed-frame path without a window.

The guest-side wrappers in `kr32os/libc/gfx.c` are not compiled by the host test
target; they run only inside the OS image.

### 12.3 Deferred coverage

- A user program that presents a dirty rectangle and checks the untouched
  pixels.
- A stable screen hash for `gfxdemo`/`gfxcheck` driven from the shell.
- Input mapping tests through `input_poll`.

## 13. Open questions

None outstanding; the D0 exit condition is met as of
2026-11-12T14:55:40-08:00. Add new questions here rather than editing a
normative table.

Resolved in this review: prefixes stay short (section 8); clip lives in
`gfx_surface` (section 2); `fb_present_rect` is a guest-side hint with no v1
host channel (section 3.1); a user program owns the whole screen while it runs
(section 3.2); `Ctrl-C` terminates the foreground process (section 3.2); text
is ASCII in v1 (section 5); scrollback is internal to the host terminal
([terminal.md](terminal.md) §2); `gfx_create` returns `NULL` on failure
(section 3.2); and the font is the OFL JetBrains Mono 10x20 rasterisation
([terminal.md](terminal.md) §3).
