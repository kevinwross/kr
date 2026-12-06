#ifndef STNG_SHIP_H
#define STNG_SHIP_H

// The USS Enterprise.
//
// Floating point members: sector position (sectorX, sectorY), stardate.
// Integer members: energy, shields, torpedoes, quadrant position.
//
// The original BASIC stored sector position as real numbers and stardate
// as a real number; energy, shields and torpedoes were integers. Those
// distinctions are preserved here because kr232 floating point and
// integer arithmetic behave differently (division, rounding, comparisons).
class Ship {
public:
    enum { kStartingEnergy = 3000, kStartingTorpedoes = 10 };

    Ship();

    // ---- Quadrant position (integers, 1..8) ----
    int quadrantX() const { return quadrantX_; }
    int quadrantY() const { return quadrantY_; }
    void setQuadrant(int x, int y);

    // ---- Sector position (floating point, 1..8) ----
    double sectorX() const { return sectorX_; }
    double sectorY() const { return sectorY_; }
    // Set sector position, rounding into the 1..8 range like cint().
    void setSector(double x, double y);

    // ---- Energy / shields / torpedoes (integers) ----
    int energy() const { return energy_; }
    int shields() const { return shields_; }
    int torpedoes() const { return torpedoes_; }

    void setEnergy(int value);
    void setShields(int value);
    void setTorpedoes(int value);

    void addEnergy(int delta);
    void addShields(int delta);
    void addTorpedoes(int delta);

    // ---- Stardate (floating point) ----
    double stardate() const { return stardate_; }
    void setStardate(double value);
    void addStardate(double delta);

    int maxEnergy() const { return kStartingEnergy; }
    int maxTorpedoes() const { return kStartingTorpedoes; }

    // ---- Device damage ----
    // Index 1..8. Negative means damaged; zero or positive operational.
    double deviceDamage(int index) const;
    void setDeviceDamage(int index, double value);
    void addDeviceDamage(int index, double delta);
    bool isDeviceOperational(int index) const;

private:
    int quadrantX_;
    int quadrantY_;
    double sectorX_;
    double sectorY_;
    int energy_;
    int shields_;
    int torpedoes_;
    double stardate_;
    double deviceDamage_[9]; // index 1..8 used
};

#endif
