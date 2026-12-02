#include "klingon.h"

Klingon::Klingon() {
    sectorX_ = 1;
    sectorY_ = 1;
    power_ = 0;
    pad_ = 0;
}

void Klingon::setPosition(int x, int y) {
    sectorX_ = x;
    sectorY_ = y;
}

void Klingon::setPower(int power) {
    power_ = power;
}

void Klingon::reducePower(int amount) {
    power_ -= amount;
    if (power_ < 0) power_ = 0;
}

void Klingon::destroy() {
    power_ = 0;
}
