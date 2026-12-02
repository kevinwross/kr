#pragma once

// Guest display declarations. sys_display_present is declared for a planned
// display syscall and has no implementation; the shipped entry points are the
// gfx_* wrappers in <kr32/gfx.h>.

typedef struct display_surface {
    unsigned int offset;
    int width;
    int height;
    int stride;
} display_surface;
int sys_display_present(void);
