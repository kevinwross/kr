#include "library_computer.h"

#include "display.h"
#include "game.h"
#include "input.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Round to nearest integer.
static int cint(double value) {
    return (int)(value + 0.5);
}

static int readNonEmpty(Input& input, char* buffer, int capacity) {
    int length;
    do {
        length = input.readLine(buffer, capacity);
    } while (length == 0);
    return length;
}

LibraryComputer::LibraryComputer() {}

void LibraryComputer::showMenu(Display& display) {
    display.writeln("Functions available from Library-Computer:");
    display.writeln("");
    display.writeln("   0 = Cumulative Galactic Record");
    display.writeln("   1 = Status Report");
    display.writeln("   2 = Photon Torpedo Data");
    display.writeln("   3 = Starbase Nav Data");
    display.writeln("   4 = Direction/Distance Calculator");
    display.writeln("   5 = Galaxy 'Region Name' Map");
    display.writeln("");
}

bool LibraryComputer::run(Game& game, Display& display, Input& input) {
    char buffer[256];

    display.write("Computer active and awaiting command: ");
    int len = readNonEmpty(input, buffer, (int)sizeof(buffer));
    if (len < 0) {
        return false;
    }
    display.writeln("");

    if (buffer[0] == '0') {
        galacticRecord(game, display);
    } else if (buffer[0] == '1') {
        statusReport(game, display);
    } else if (buffer[0] == '2') {
        torpedoData(game, display);
    } else if (buffer[0] == '3') {
        navData(game, display);
    } else if (buffer[0] == '4') {
        directionDistance(game, display, input);
    } else if (buffer[0] == '5') {
        galaxyMap(game, display);
    } else {
        showMenu(display);
    }
    return true;
}

void LibraryComputer::galacticRecord(Game& game, Display& display) {
    char line[128];
    int x, y;

    snprintf(line, sizeof(line),
             "\n     Computer Record of Galaxy for Quadrant %d,%d\n\n",
             game.ship().quadrantX(), game.ship().quadrantY());
    display.writeln(line);
    display.writeln("     1     2     3     4     5     6     7     8");

    for (x = 1; x <= Galaxy::kSize; x++) {
        display.writeln("   ----- ----- ----- ----- ----- ----- ----- -----");
        snprintf(line, sizeof(line), "%d", x);
        display.write(line);
        for (y = 1; y <= Galaxy::kSize; y++) {
            display.write("   ");
            int code = game.galaxy().recordCode(x, y);
            if (code == 0) {
                display.write("***");
            } else {
                snprintf(line, sizeof(line), "%3.3d", code);
                display.write(line);
            }
        }
        display.writeln("");
    }
    display.writeln("   ----- ----- ----- ----- ----- ----- ----- -----\n");
}

void LibraryComputer::statusReport(Game& game, Display& display) {
    char line[128];
    const char* sX = (game.totalKlingons() > 1) ? "s" : "";

    display.writeln("   Status Report:");
    display.writeln("");

    snprintf(line, sizeof(line), "Klingon%s Left: %d", sX, game.totalKlingons());
    display.writeln(line);

    double remaining = 0.1 * (double)cint((game.endOfTimeStardate() - game.stardate()) * 10.0);
    snprintf(line, sizeof(line), "Mission must be completed in %4.1f stardates", remaining);
    display.writeln(line);

    if (game.totalStarbases() < 1) {
        display.writeln("Your stupidity has left you on your own in the galaxy");
        display.writeln(" -- you have no starbases left!");
    } else {
        const char* sbX = "s";
        if (game.totalStarbases() < 2) sbX = "";
        snprintf(line, sizeof(line),
                 "The Federation is maintaining %d starbase%s in the galaxy",
                 game.totalStarbases(), sbX);
        display.writeln(line);
    }
    display.writeln("");
}

void LibraryComputer::torpedoData(Game& game, Display& display) {
    if (game.klingonsInQuadrant() <= 0) {
        display.writeln("Science Officer Spock reports:");
        display.writeln("  'Sensors show no enemy ships in this quadrant.'\n");
        return;
    }

    char line[128];
    const char* sX = (game.klingonsInQuadrant() > 1) ? "s" : "";
    snprintf(line, sizeof(line),
             "From Enterprise to Klingon battlecruiser%s:\n\n", sX);
    display.writeln(line);

    for (int i = 1; i <= 3; i++) {
        if (game.klingonPower(i) > 0) {
            game.setNavData((double)game.klingonSectorX(i),
                            (double)game.klingonSectorY(i),
                            game.ship().sectorX(), game.ship().sectorY());
            game.computeVector(display);
        }
    }
}

void LibraryComputer::navData(Game& game, Display& display) {
    if (game.starbasesInQuadrant() <= 0) {
        display.writeln("Mr. Spock reports,");
        display.writeln("  'Sensors show no starbases in this quadrant.'\n");
        return;
    }

    game.setNavData((double)game.starbaseSectorX(), (double)game.starbaseSectorY(),
                    game.ship().sectorX(), game.ship().sectorY());
    game.computeVector(display);
}

void LibraryComputer::directionDistance(Game& game, Display& display, Input& input) {
    char buffer[256];
    double c1, a, w1, x;

    display.writeln("Direction/Distance Calculator\n");
    snprintf(buffer, sizeof(buffer),
             "You are at quadrant %d,%d sector %d,%d\n\n",
             game.ship().quadrantX(), game.ship().quadrantY(),
             cint(game.ship().sectorX()), cint(game.ship().sectorY()));
    display.writeln(buffer);

    display.write("Please enter initial X coordinate: ");
    int len = readNonEmpty(input, buffer, (int)sizeof(buffer));
    if (len < 0) return;
    c1 = (double)atoi(buffer);

    display.write("Please enter initial Y coordinate: ");
    len = readNonEmpty(input, buffer, (int)sizeof(buffer));
    if (len < 0) return;
    a = (double)atoi(buffer);

    display.write("Please enter final X coordinate: ");
    len = readNonEmpty(input, buffer, (int)sizeof(buffer));
    if (len < 0) return;
    w1 = (double)atoi(buffer);

    display.write("Please enter final Y coordinate: ");
    len = readNonEmpty(input, buffer, (int)sizeof(buffer));
    if (len < 0) return;
    x = (double)atoi(buffer);

    game.setNavData(w1, x, c1, a);
    game.computeVector(display);
}

void LibraryComputer::galaxyMap(Game& game, Display& display) {
    char line[128];
    int x, y;

    display.writeln("\n                   The Galaxy\n\n");
    display.writeln("    1     2     3     4     5     6     7     8");

    for (x = 1; x <= Galaxy::kSize; x++) {
        snprintf(line, sizeof(line), "  ----- ----- ----- ----- ----- ----- ----- -----");
        display.writeln(line);

        snprintf(line, sizeof(line), "%d ", x);
        display.write(line);

        game.quadrantName(x, 1, line, sizeof(line), true);
        int nameLen = (int)strlen(line);
        int leftPad = 11 - nameLen / 2;
        if (leftPad < 0) leftPad = 0;
        for (int p = 0; p < leftPad; ++p) display.write(" ");
        display.write(line);
        for (int p = 0; p < leftPad; ++p) display.write(" ");
        if (nameLen % 2 == 0) display.write(" ");

        game.quadrantName(x, 5, line, sizeof(line), true);
        nameLen = (int)strlen(line);
        leftPad = 12 - nameLen / 2;
        if (leftPad < 0) leftPad = 0;
        for (int p = 0; p < leftPad; ++p) display.write(" ");
        display.write(line);
        display.writeln("");
    }
    display.writeln("  ----- ----- ----- ----- ----- ----- ----- -----\n");
}
