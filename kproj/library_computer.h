#ifndef STNG_LIBRARY_COMPUTER_H
#define STNG_LIBRARY_COMPUTER_H

class Display;
class Game;
class Input;

// The Library Computer: computer functions accessible via the 'com'
// command. Provides galactic record, status report, torpedo data, nav
// data, direction/distance calculator and galaxy map.
class LibraryComputer {
public:
    LibraryComputer();

    // Run the computer command loop. Returns true if the game should
    // continue, false if it should end.
    bool run(Game& game, Display& display, Input& input);

private:
    void galacticRecord(Game& game, Display& display);
    void statusReport(Game& game, Display& display);
    void torpedoData(Game& game, Display& display);
    void navData(Game& game, Display& display);
    void directionDistance(Game& game, Display& display, Input& input);
    void galaxyMap(Game& game, Display& display);
    void showMenu(Display& display);
};

#endif
