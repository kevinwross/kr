#ifndef STNG_GAME_H
#define STNG_GAME_H

#include "galaxy.h"
#include "quadrant.h"
#include "ship.h"
#include "klingon.h"

// forward declarations
class Display;
class Input;
class Random;

// The Star Trek game engine.
//
// Holds all game state and runs the command loop. Display and input are
// injected through abstract interfaces so they can be replaced without
// changing game logic.
class Game {
public:
    Game(Display* display, Input* input, Random* random);

    // Run the game: intro, then new game loop until the player resigns
    // or the game ends.
    void run();

    // ---- Accessors used by LibraryComputer and other modules ----
    Ship& ship() { return ship_; }
    const Ship& ship() const { return ship_; }

    Galaxy& galaxy() { return galaxy_; }
    const Galaxy& galaxy() const { return galaxy_; }

    Quadrant& quadrant() { return quadrant_; }
    const Quadrant& quadrant() const { return quadrant_; }

    Klingon& klingon(int index) { return klingons_[index]; }
    const Klingon& klingon(int index) const { return klingons_[index]; }

    int klingonsInQuadrant() const { return k3_; }
    int starbasesInQuadrant() const { return b3_; }
    int totalKlingons() const { return k9_; }
    int totalStarbases() const { return b9_; }
    int klingonsAtStart() const { return k7_; }

    int klingonSectorX(int index) const { return klingons_[index].sectorX(); }
    int klingonSectorY(int index) const { return klingons_[index].sectorY(); }
    int klingonPower(int index) const { return klingons_[index].power(); }

    int starbaseSectorX() const { return quadrant_.starbaseX(); }
    int starbaseSectorY() const { return quadrant_.starbaseY(); }

    double endOfTimeStardate() const { return (double)(t0_ + t9_); }
    double stardate() const { return t_; }

    // ---- Navigation helpers (also used by LibraryComputer) ----
    void setNavData(double x, double y, double c1, double a);
    void computeVector(Display& display);
    void quadrantName(int x, int y, char* buffer, int capacity, bool regionOnly);

    // ---- Game flow ----
    void newGame();
    void endOfTime();
    void wonGame();
    void endOfGame();

private:
    void intro();
    void initialize();
    void newQuadrant();

    // Commands
    void courseControl();
    void shortRangeScan();
    void longRangeScan();
    void phaserControl();
    void photonTorpedoes();
    void damageControl();
    void shieldControl();
    void libraryComputer();
    void resignCommand();

    // Klingons / damage
    void klingonsMove();
    void klingonsShoot();
    void repairDamage(double warpFactor);
    void maneuverEnergy(int distance);

    // Navigation helpers
    void exceedQuadrantLimits(double endX, double endY, double warpFactor);
    void completeManeuver(double warpFactor);
    void torpedoHit();
    void sub1(Display& display);
    void sub2(Display& display);

    // Quadrant helpers
    void findEmptyPlace();
    void insertInQuadrant(const char* code);
    void stringCompare();

    // ---- State ----
    Display* display_;
    Input* input_;
    Random* random_;

    Ship ship_;
    Galaxy galaxy_;
    Quadrant quadrant_;
    Klingon klingons_[4]; // index 1..3 used

    int k3_;   // Klingons in current quadrant
    int b3_;   // Starbases in current quadrant
    int s3_;   // Stars in current quadrant
    int k9_;   // Total Klingons left
    int b9_;   // Total starbases
    int k7_;   // Klingons at start
    int t0_;   // Starting stardate (integer base)
    int t9_;   // End of time (days)
    double t_; // Current stardate (floating point)
    int d0_;   // Docked flag
    int d1_;   // Damage repair flag
    bool gameOver_; // Set when the current mission has ended
    double d4_; // Damage repair random
    int g5_;   // Quadrant name flag

    // Navigation working values
    double navX_;
    double navY_;
    double navC1_;
    double navA_;
    double navBase_;

    // String compare: the 3-char code currently being matched, and result.
    char currentCode_[4];
    int z3_;

    // Temporary sector coordinates (cint of ship sector)
    int z1_;
    int z2_;
};

#endif
