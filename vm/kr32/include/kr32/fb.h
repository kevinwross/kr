#pragma once

// Guest framebuffer declarations, read by krc through the include path the
// OS build passes. tests/unit/test_guest_headers.cpp compiles them against the
// krc sysroot.

typedef struct fb_info {
    unsigned int width;
    unsigned int height;
    unsigned int stride_bytes;
    unsigned int format;
    unsigned int frame;
} fb_info;
int fb_probe(void);
int fb_mode(int width, int height);
int fb_info_get(fb_info *out);
unsigned int *fb_back(void);
unsigned int *fb_front(void);
int fb_present(void);
int fb_present_rect(int x, int y, int width, int height);
