/*
 * mandelbrot.cpp - a Mandelbrot plot on the kr232 framebuffer.
 *
 * The program draws into the framebuffer's back surface with the full RGB
 * palette (the terminal's 16-colour palette is not involved), presents it with
 * gfx_present(), and waits for q/Q on the display key queue. The screen
 * prompt is written through the shared text display, so in krdbg the plot appears
 * in the VIDEO tab and the prompt in the DISPLAY tab.
 *
 * Build (kernel mode, no libc; from the KRCompiler root):
 *   krc --target=kr232 -c /path/to/mandelbrot.cpp -o build/mandelbrot.o
 *   krc --target=kr232 -c targets/kr232/runtime/crt0.s -o build/crt0.o
 *   krc --target=kr232 -c targets/kr232/runtime/gfx.c -o build/gfx.o
 *   krc --target=kr232 -c targets/kr232/runtime/display.c -o build/display.o
 *   krc --target=kr232 -c targets/kr232/runtime/display_call.s -o build/display_call.o
 *   krc --target=kr232 -c targets/kr232/runtime/input.c -o build/input.o
 *   krld --entry=_start build/crt0.o build/mandelbrot.o build/gfx.o \
 *       build/display.o build/display_call.o build/input.o -o build/mandelbrot.kr232
 *
 * Run headless with input q after the plot:
 *   kr232 vm build/mandelbrot.kr232 --display=null --input q --frame-hash
 */

#include <krc/display.h>
#include <kr232/fb.h>
#include <kr232/gfx.h>
#include <kr232/input.h>

#include <stdint.h>

#define APERTURE_BASE 0xFC000000u
#define FB_PAGE ((volatile uint32_t*)0xFFF04000u)
#define FB_FRONT_OFFSET 5u  /* page word 0x14 */
#define FB_BACK_OFFSET 6u   /* page word 0x18 */

/* A 200x150 plot, scaled into the default 800x600 framebuffer. The fixed point
   is Q12: the Mandelbrot iteration's products stay well inside 32 bits, and the
   kr232 ABI has no 64-bit integer. */
#define PLOT_WIDTH 200
#define PLOT_HEIGHT 150
#define MAX_ITERATIONS 64
#define Q12 4096
#define REAL_MIN (-9011) /* -2.2 * 4096 */
#define REAL_MAX 3277   /*  0.8 * 4096 */
#define IMAG_MIN (-4915) /* -1.2 * 4096 */
#define IMAG_MAX 4915   /*  1.2 * 4096 */

static volatile uint32_t* surface_at(unsigned offset) {
    return (volatile uint32_t*)(APERTURE_BASE + offset);
}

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

static void plot(void) {
    const unsigned width = fb_width();
    const unsigned height = fb_height();
    const unsigned stride = fb_stride() / 4u;
    const int scale_x = (int)(width / PLOT_WIDTH);
    const int scale_y = (int)(height / PLOT_HEIGHT);

    for (int py = 0; py < PLOT_HEIGHT; ++py) {
        /* Both surfaces are kept in step: a FLIP swaps FRONT and BACK, so a row
           written only to the current back would leave the next presented frame
           with just that row. */
        volatile uint32_t* front = surface_at(FB_PAGE[FB_FRONT_OFFSET]);
        volatile uint32_t* back = surface_at(FB_PAGE[FB_BACK_OFFSET]);
        const int ci = IMAG_MIN + (py * (IMAG_MAX - IMAG_MIN)) / PLOT_HEIGHT;
        for (int px = 0; px < PLOT_WIDTH; ++px) {
            const int cr = REAL_MIN + (px * (REAL_MAX - REAL_MIN)) / PLOT_WIDTH;
            const int iterations = escape_iterations(cr, ci);
            const uint32_t colour =
                iterations == MAX_ITERATIONS ? 0u : palette_colour(iterations);
            for (int sy = 0; sy < scale_y; ++sy) {
                const unsigned y = (unsigned)(py * scale_y + sy);
                if (y >= height) {
                    break;
                }
                for (int sx = 0; sx < scale_x; ++sx) {
                    const unsigned x = (unsigned)(px * scale_x + sx);
                    if (x < width) {
                        front[y * stride + x] = colour;
                        back[y * stride + x] = colour;
                    }
                }
            }
        }
        /* Present each finished source row so the plot appears progressively
           instead of staying on the previous back buffer until the last row. */
        gfx_present();
    }
}

int main(void) {
    display_set_color(0xFFE0E8F0u, 0xFF101828u);
    display_clear();
    display_puts("Mandelbrot on the kr232 framebuffer");
    display_puts("\nPress q to quit.\n");

    plot();

    for (;;) {
        const int key = display_get_key();
        if (key == 'q' || key == 'Q') {
            break;
        }
        if (key == DISPLAY_END_OF_INPUT) {
            break;
        }
        /* A framebuffer program may be driven from the keyboard page rather than
           the terminal queue; accept q there too. */
        const unsigned event = input_next();
        if (event != KR232_NO_EVENT && (event & 0xFFu) == (unsigned)'q') {
            break;
        }
    }
    return 0;
}
