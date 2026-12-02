#ifndef STNG_RANDOM_H
#define STNG_RANDOM_H

// Pseudo-random number generator.
// Encapsulates rand()/srand() so the game is not coupled to the global
// C library state and can be re-seeded for reproducible scenarios.
class Random {
public:
    // s == 0 seeds from the current time; otherwise seeds with s.
    Random(unsigned int s = 0);

    void seed(unsigned int s);

    // Return an integer in the inclusive range [1, spread].
    int next(int spread);

    // Return a floating point value in [0.0, 1.0).
    double fraction();
};

#endif
