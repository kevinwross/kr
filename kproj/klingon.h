#ifndef STNG_KLINGON_H
#define STNG_KLINGON_H

// A single Klingon battlecruiser.
//
// Position is integer sector coordinates (1..8). Power is an integer
// representing remaining combat strength (roughly 100-300 at start).
class Klingon {
public:
    Klingon();

    int sectorX() const { return sectorX_; }
    int sectorY() const { return sectorY_; }
    int power() const { return power_; }
    bool destroyed() const { return power_ <= 0; }

    void setPosition(int x, int y);
    void setPower(int power);
    void reducePower(int amount);
    void destroy();

private:
    int sectorX_;
    int sectorY_;
    int power_;
    int pad_; // pad to 16 bytes (power of two) for kr232 array element size
};

#endif
