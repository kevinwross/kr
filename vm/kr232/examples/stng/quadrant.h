#ifndef STNG_QUADRANT_H
#define STNG_QUADRANT_H

#include "device.h"

class Ship;
class Klingon;

// A single 8x8 quadrant of space.
//
// The quadrant holds the Enterprise, Klingons, starbases and stars in
// their sectors. Sector contents are tracked as a 3-character display
// code plus domain objects, mirroring the original's sQ[] string and
// k[][] Klingon table.
//
// Sector coordinates are 1..8. Sector position on the Enterprise is
// floating point; the display grid uses the cint()-rounded integer.
class Quadrant {
public:
    enum { kSize = 8, kDisplayWidth = 24 }; // 8 sectors * 3 chars

    Quadrant();

    // Sector contents codes (3 chars each, matching the original).
    enum Content {
        kEmpty = 0,
        kEnterprise = 1,
        kKlingon = 2,
        kStarbase = 3,
        kStar = 4
    };

    // Number of Klingons, starbases, stars in this quadrant.
    int klingonCount() const { return klingonCount_; }
    int starbaseCount() const { return starbaseCount_; }
    int starCount() const { return starCount_; }
    void setKlingonCount(int v) { klingonCount_ = v; }
    void setStarbaseCount(int v) { starbaseCount_ = v; }
    void setStarCount(int v) { starCount_ = v; }

    // Starbase sector (when starbaseCount > 0).
    int starbaseX() const { return starbaseX_; }
    int starbaseY() const { return starbaseY_; }
    void setStarbase(int x, int y);

    // Content at a sector (rounded integer coordinates).
    Content contentAt(int x, int y) const;
    void setContent(int x, int y, Content content);

    // The 3-char display code for a sector.
    const char* displayCode(int x, int y) const;

    // Render the quadrant to a 194-char string (8 rows x 24 chars + NUL).
    // Mirrors the original sQ[] buffer.
    void render(char* buffer, int capacity) const;

    // Clear all sector contents.
    void clearContents();

    // Docked state.
    bool docked() const { return docked_; }
    void setDocked(bool v) { docked_ = v; }

private:
    int klingonCount_;
    int starbaseCount_;
    int starCount_;
    int starbaseX_;
    int starbaseY_;
    bool docked_;
    Content sectors_[9 * 9]; // flat 9x9, index x * 9 + y, 1..8
};

#endif
