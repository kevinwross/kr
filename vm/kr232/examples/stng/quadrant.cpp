#include "quadrant.h"

#include <string.h>

Quadrant::Quadrant() {
    klingonCount_ = 0;
    starbaseCount_ = 0;
    starCount_ = 0;
    starbaseX_ = 1;
    starbaseY_ = 1;
    docked_ = false;
    clearContents();
}

void Quadrant::setStarbase(int x, int y) {
    starbaseX_ = x;
    starbaseY_ = y;
}

Quadrant::Content Quadrant::contentAt(int x, int y) const {
    if (x < 1 || x > kSize || y < 1 || y > kSize) return kEmpty;
    return sectors_[x * 9 + y];
}

void Quadrant::setContent(int x, int y, Content content) {
    if (x < 1 || x > kSize || y < 1 || y > kSize) return;
    sectors_[x * 9 + y] = content;
}

const char* Quadrant::displayCode(int x, int y) const {
    switch (contentAt(x, y)) {
        case kEnterprise: return "<*>";
        case kKlingon:    return "+K+";
        case kStarbase:   return ">!<";
        case kStar:       return " * ";
        default:          return "   ";
    }
}

void Quadrant::render(char* buffer, int capacity) const {
    // 8 rows, each 24 chars (8 sectors * 3), plus a NUL.
    // Index: ((y-1) * 3) + ((x-1) * 24)  (0-based for C string)
    int index = 0;
    for (int y = 1; y <= kSize; ++y) {
        for (int x = 1; x <= kSize; ++x) {
            const char* code = displayCode(x, y);
            for (int c = 0; c < 3; ++c) {
                if (index + 1 < capacity) {
                    buffer[index] = code[c];
                }
                ++index;
            }
        }
    }
    if (index < capacity) {
        buffer[index] = '\0';
    }
}

void Quadrant::clearContents() {
    for (int x = 1; x <= kSize; ++x) {
        for (int y = 1; y <= kSize; ++y) {
            sectors_[x * 9 + y] = kEmpty;
        }
    }
}
