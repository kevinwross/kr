#include "galaxy.h"

Galaxy::Galaxy() {
    totalKlingons_ = 0;
    totalStarbases_ = 0;
    for (int x = 0; x <= Quadrant::kSize; ++x) {
        for (int y = 0; y <= Quadrant::kSize; ++y) {
            codes_[x * 9 + y] = 0;
            records_[x * 9 + y] = 0;
        }
    }
}

int Galaxy::quadrantCode(int x, int y) const {
    if (x < 1 || x > Quadrant::kSize || y < 1 || y > Quadrant::kSize) return 0;
    return codes_[x * 9 + y];
}

void Galaxy::setQuadrantCode(int x, int y, int code) {
    if (x < 1 || x > Quadrant::kSize || y < 1 || y > Quadrant::kSize) return;
    codes_[x * 9 + y] = code;
}

int Galaxy::recordCode(int x, int y) const {
    if (x < 1 || x > Quadrant::kSize || y < 1 || y > Quadrant::kSize) return 0;
    return records_[x * 9 + y];
}

void Galaxy::setRecordCode(int x, int y, int code) {
    if (x < 1 || x > Quadrant::kSize || y < 1 || y > Quadrant::kSize) return;
    records_[x * 9 + y] = code;
}

int Galaxy::klingonsIn(int x, int y) const {
    return quadrantCode(x, y) / 100;
}

int Galaxy::starbasesIn(int x, int y) const {
    return (quadrantCode(x, y) / 10) % 10;
}

int Galaxy::starsIn(int x, int y) const {
    return quadrantCode(x, y) % 10;
}
