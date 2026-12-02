#ifndef STNG_GALAXY_H
#define STNG_GALAXY_H

#include "quadrant.h"

// The galaxy: an 8x8 grid of quadrants.
//
// Each quadrant is encoded as a 3-digit number: klingons*100 +
// starbases*10 + stars, matching the original g[][] / z[][] arrays.
class Galaxy {
public:
    Galaxy();

    // Quadrant code: klingons*100 + starbases*10 + stars.
    int quadrantCode(int x, int y) const;
    void setQuadrantCode(int x, int y, int code);

    // Cumulative record (what the player has seen): same encoding.
    int recordCode(int x, int y) const;
    void setRecordCode(int x, int y, int code);

    // Component accessors.
    int klingonsIn(int x, int y) const;
    int starbasesIn(int x, int y) const;
    int starsIn(int x, int y) const;

    // Total counts across the galaxy.
    int totalKlingons() const { return totalKlingons_; }
    int totalStarbases() const { return totalStarbases_; }
    void setTotalKlingons(int v) { totalKlingons_ = v; }
    void setTotalStarbases(int v) { totalStarbases_ = v; }

private:
    int codes_[9 * 9];   // flat 9x9, index x * 9 + y, 1..8
    int records_[9 * 9]; // flat 9x9, index x * 9 + y, 1..8
    int totalKlingons_;
    int totalStarbases_;
};

#endif
