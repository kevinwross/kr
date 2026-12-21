/*
 * mandelbrot.cpp - a user-mode Mandelbrot plot on the kr232 framebuffer.
 *
 * The program runs under the minimal kr232 kernel and uses only the user-mode
 * packages: fb_width/height (fb_user), gfx_upload/gfx_present (gfx_user) and
 * cons_puts/cons_getc (cons_user). It never touches the framebuffer aperture
 * or the MMIO pages; those are kernel-only. Pixels are rendered into a user-RAM
 * buffer and copied to the framebuffer's current back surface by gfx_upload,
 * then presented with gfx_present (one FLIP through SYSCALL 17).
 *
 * Build (user mode under the minimal kernel), using the user runtime
 * crt0_user.s + libc_user.c + syscall.s, the user packages cons_user,
 * fb_user, gfx_user and syscall6, and kernel.kr232. Link the user image at
 * 0x08000000 with entry _start. A v2 kr232 project does this with Boot =
 * minimal kernel and Runtime = user runtime; no direct device/source paths are
 * needed in the project.
 *
 * Run headless with q after the plot:
 *   kr232 vm kernel.kr232 --user mandelbrot.kr232 --display=null \
 *       --display-input q --frame-hash
 */

#include <kr232/cons.h>
#include <kr232/fb.h>
#include <kr232/gfx.h>

#include <stdint.h>

/* The plot is computed at 200x150 and scaled to the current framebuffer size
 * (the default 800x600 gives an exact 4x4 scale). Keep the render target in
 * user RAM: the kr232 frontend supports modes up to 1920x1080. */
#define PLOT_WIDTH 200
#define PLOT_HEIGHT 150
#define MAX_FRAMEBUFFER_WIDTH 1920
#define MAX_FRAMEBUFFER_HEIGHT 1080
#define MAX_ITERATIONS 64
#define Q12 4096
#define REAL_MIN (-9011) /* -2.2 * 4096 */
#define REAL_MAX 3277   /*  0.8 * 4096 */
#define IMAG_MIN (-4915) /* -1.2 * 4096 */
#define IMAG_MAX 4915   /*  1.2 * 4096 */

static uint32_t pixels[MAX_FRAMEBUFFER_WIDTH * MAX_FRAMEBUFFER_HEIGHT];
static uint32_t cells[PLOT_WIDTH * PLOT_HEIGHT];

/* A six-segment RGB wheel; t runs 0..1535 so every channel takes its full
   0..255 range. Most escapes happen well before MAX_ITERATIONS, so the wheel is
   spread over 24 iterations rather than the full iteration range: otherwise the
   plot is almost all red and yellow instead of using the full palette. */
static uint32_t palette_colour(int iteration) {
    int t = (iteration * 1536) / 24;
    if (t >= 1536) {
        t = 1535;
    }
    const int region = t / 256;
    const int position = t % 256;
    int red = 0;
    int green = 0;
    int blue = 0;
    switch (region) {
        case 0:
            red = 255;
            green = position;
            break;
        case 1:
            red = 255 - position;
            green = 255;
            break;
        case 2:
            green = 255;
            blue = position;
            break;
        case 3:
            green = 255 - position;
            blue = 255;
            break;
        case 4:
            red = position;
            blue = 255;
            break;
        default:
            red = 255;
            blue = 255 - position;
            break;
    }
    return KR232_COLOR(red, green, blue);
}

static int escape_iterations(int cr, int ci) {
    int zr = 0;
    int zi = 0;
    int iteration = 0;
    while (iteration < MAX_ITERATIONS) {
        const int zr2 = (zr * zr) >> 12;
        const int zi2 = (zi * zi) >> 12;
        if (zr2 + zi2 > 4 * Q12) {
            return iteration;
        }
        const int next_zi = ((zr * zi) >> 11) + ci;
        zr = zr2 - zi2 + cr;
        zi = next_zi;
        ++iteration;
    }
    return MAX_ITERATIONS;
}

static void render_plot(unsigned width, unsigned height) {
    for (int py = 0; py < PLOT_HEIGHT; ++py) {
        const int ci = IMAG_MIN + (py * (IMAG_MAX - IMAG_MIN)) / PLOT_HEIGHT;
        for (int px = 0; px < PLOT_WIDTH; ++px) {
            const int cr = REAL_MIN + (px * (REAL_MAX - REAL_MIN)) / PLOT_WIDTH;
            const int iterations = escape_iterations(cr, ci);
            cells[py * PLOT_WIDTH + px] =
                iterations == MAX_ITERATIONS ? 0u : palette_colour(iterations);
        }
    }

    /* Scale the 200x150 cells over the actual mode into a tightly packed
       user-RAM image. gfx_upload copies it into the framebuffer's BACK
       surface; gfx_present then flips FRONT and BACK. */
    for (unsigned y = 0; y < height; ++y) {
        const unsigned py = (unsigned)((int)y * PLOT_HEIGHT / (int)height);
        const uint32_t* row = cells + py * PLOT_WIDTH;
        for (unsigned x = 0; x < width; ++x) {
            const unsigned px = (unsigned)((int)x * PLOT_WIDTH / (int)width);
            pixels[y * width + x] = row[px];
        }
    }
}

int main(void) {
    cons_puts("Mandelbrot on the kr232 framebuffer\nPress q to quit.\n");

    const unsigned width = fb_width();
    const unsigned height = fb_height();
    if (width == 0u || height == 0u ||
        width > MAX_FRAMEBUFFER_WIDTH || height > MAX_FRAMEBUFFER_HEIGHT) {
        cons_puts("Mandelbrot: framebuffer mode is not supported\n");
        return 1;
    }

    render_plot(width, height);

    if (gfx_upload(pixels, (int)width, (int)height,
                   (int)(width * (unsigned)sizeof(uint32_t))) != 0) {
        cons_puts("Mandelbrot: framebuffer upload failed\n");
        return 1;
    }
    gfx_present();
    cons_puts("Plot presented. Press q to quit.\n");

    for (;;) {
        const int key = cons_getc();
        if (key == 'q' || key == 'Q' || key < 0) {
            break;
        }
    }
    return 0;
}
