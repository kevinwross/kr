#include "display.h"
#include "game.h"
#include "library_computer.h"
#include "random.h"
#include "input.h"

#include "kr232_display.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Round to nearest integer, matching the original BASIC cint():
// add 0.5 and truncate toward zero.
static int cint(double value) {
    return (int)(value + 0.5);
}

// 3-character display codes for sector contents.
static const char* kEmptyCode   = "   ";
static const char* kEntCode     = "<*>";
static const char* kKlingonCode = "+K+";
static const char* kStarbaseCode= ">!<";
static const char* kStarCode    = " * ";

Game::Game(Display* display, Input* input, Random* random)
    : display_(display), input_(input), random_(random),
      ship_(), galaxy_(), quadrant_(),
      k3_(0), b3_(0), s3_(0), k9_(0), b9_(0), k7_(0),
      t0_(0), t9_(0), t_(0.0), d0_(0), d1_(0), d4_(0.0), g5_(0),
      navX_(0.0), navY_(0.0), navC1_(0.0), navA_(0.0),
      z3_(0), z1_(0), z2_(0) {
    currentCode_[0] = '\0';
}

void Game::run() {
    intro();
    // newGame() is the full session: it initializes the galaxy, builds the first
    // quadrant, scans it, and then runs the command loop until the player
    // resigns, wins, runs out of time, or reaches end of input.
    newGame();
}

void Game::newQuadrant() {
    int i;

    // Save current quadrant to cumulative record.
    galaxy_.setRecordCode(ship_.quadrantX(), ship_.quadrantY(),
                          galaxy_.quadrantCode(ship_.quadrantX(), ship_.quadrantY()));

    k3_ = 0;
    b3_ = 0;
    s3_ = 0;
    g5_ = 0;
    d4_ = (double)random_->next(100) / 100.0 / 50.0;

    // Quadrant name
    char name[64];
    quadrantName(ship_.quadrantX(), ship_.quadrantY(), name, (int)sizeof(name));

    if (ship_.quadrantX() >= 1 && ship_.quadrantX() <= 8 &&
        ship_.quadrantY() >= 1 && ship_.quadrantY() <= 8) {
        if (t0_ != (int)t_) {
            char line[128];
            snprintf(line, sizeof(line), "Now entering %s quadrant...\n\n", name);
            display_->writeln(line);
        } else {
            display_->writeln("Your mission begins with your starship located");
            char line[128];
            snprintf(line, sizeof(line), "in the galactic quadrant %s.\n\n", name);
            display_->writeln(line);
        }
    }

    k3_ = galaxy_.klingonsIn(ship_.quadrantX(), ship_.quadrantY());
    b3_ = galaxy_.starbasesIn(ship_.quadrantX(), ship_.quadrantY());
    s3_ = galaxy_.starsIn(ship_.quadrantX(), ship_.quadrantY());

    if (k3_ > 0) {
        display_->writeln("Combat Area  Condition Red");
        if (ship_.energy() < 200) {
            display_->writeln("Shields Dangerously Low");
        }
    }

    for (i = 1; i <= 3; i++) {
        klingons_[i].setPower(0);
    }

    quadrant_.clearContents();
    quadrant_.setKlingonCount(k3_);
    quadrant_.setStarbaseCount(b3_);
    quadrant_.setStarCount(s3_);

    // Position the Enterprise in its current sector.
    z1_ = cint(ship_.sectorX());
    z2_ = cint(ship_.sectorY());
    strcpy(currentCode_, kEntCode);
    insertInQuadrant(kEntCode);

    // Place this quadrant's Klingons, then the starbase, then the stars. Each
    // search picks an empty sector; the resulting sector map is what SRS draws
    // and what navigation/torpedo collision tests inspect.
    for (i = 1; i <= k3_ && i <= 3; i++) {
        findEmptyPlace();
        klingons_[i].setPosition(z1_, z2_);
        klingons_[i].setPower(100 + random_->next(100) - 1);
        strcpy(currentCode_, kKlingonCode);
        insertInQuadrant(kKlingonCode);
    }

    if (b3_ > 0) {
        findEmptyPlace();
        quadrant_.setStarbase(z1_, z2_);
        strcpy(currentCode_, kStarbaseCode);
        insertInQuadrant(kStarbaseCode);
    }

    for (i = 0; i < s3_; i++) {
        findEmptyPlace();
        strcpy(currentCode_, kStarCode);
        insertInQuadrant(kStarCode);
    }

    return;
}

void Game::intro() {
    display_->writeln("");
    display_->writeln(" ************************************");
    display_->writeln(" *                                  *");
    display_->writeln(" *                                  *");
    display_->writeln(" *      * * Super Star Trek * *     *");
    display_->writeln(" *                                  *");
    display_->writeln(" *                                  *");
    display_->writeln(" ************************************");

    display_->writeln("");
    display_->writeln("                         ------*------");
    display_->writeln("         -------------   `---  ------'");
    display_->writeln("         `-------- --'      / /");
    display_->writeln("                  \\-------  --");
    display_->writeln("                  '-----------'");
    display_->writeln("");
    display_->writeln("       The USS Enterprise --- NCC - 1701");

    t_ = (double)(random_->next(20) + 20) * 100.0;
}

void Game::newGame() {
    initialize();
    newQuadrant();
    shortRangeScan();

    while (true) {
        // Stranded check: insufficient energy and shields can't help.
        if (ship_.shields() + ship_.energy() <= 10 &&
            (ship_.energy() < 10 || ship_.deviceDamage(Device::kShieldControl) < 0.0)) {
            display_->writeln("** Fatal Error **   ");
            display_->writeln("You've just stranded your ship in space.");
            display_->writeln("You have insufficient maneuvering energy,");
            display_->writeln("and Shield Control is presently");
            display_->writeln("incapable of cross circuiting to engine room!!");
            endOfTime();
            return;
        }

        display_->write("Command? ");
        char buffer[256];
        int len = input_->readLine(buffer, (int)sizeof(buffer));
        if (len < 0) {
            // End of input: treat as resign.
            resignCommand();
            return;
        }
        display_->writeln("");

        if (strncmp(buffer, "nav", 3) == 0) {
            courseControl();
        } else if (strncmp(buffer, "srs", 3) == 0) {
            shortRangeScan();
        } else if (strncmp(buffer, "lrs", 3) == 0) {
            longRangeScan();
        } else if (strncmp(buffer, "pha", 3) == 0) {
            phaserControl();
        } else if (strncmp(buffer, "tor", 3) == 0) {
            photonTorpedoes();
        } else if (strncmp(buffer, "she", 3) == 0) {
            shieldControl();
        } else if (strncmp(buffer, "dam", 3) == 0) {
            damageControl();
        } else if (strncmp(buffer, "com", 3) == 0) {
            libraryComputer();
        } else if (strncmp(buffer, "xxx", 3) == 0) {
            resignCommand();
            return;
        } else {
            display_->writeln("Enter one of the following:");
            display_->writeln("");
            display_->writeln("  nav - To Set Course");
            display_->writeln("  srs - Short Range Sensors");
            display_->writeln("  lrs - Long Range Sensors");
            display_->writeln("  pha - Phasers");
            display_->writeln("  tor - Photon Torpedoes");
            display_->writeln("  she - Shield Control");
            display_->writeln("  dam - Damage Control");
            display_->writeln("  com - Library Computer");
            display_->writeln("  xxx - Resign Command");
            display_->writeln("");
        }
    }
}

void Game::initialize() {
    int i, j;

    t0_ = (int)t_;
    t9_ = 25 + random_->next(10);

    // Initialize Enterprise
    d0_ = 0;
    ship_.setEnergy(Ship::kStartingEnergy);
    ship_.setTorpedoes(Ship::kStartingTorpedoes);
    ship_.setShields(0);

    ship_.setQuadrant(random_->next(8), random_->next(8));
    ship_.setSector((double)random_->next(8), (double)random_->next(8));

    for (i = 1; i <= 8; i++) {
        ship_.setDeviceDamage(i, 0.0);
    }

    // Setup what exists in galaxy
    for (i = 1; i <= 8; i++) {
        for (j = 1; j <= 8; j++) {
            k3_ = 0;
            galaxy_.setRecordCode(i, j, 0);

            int r1 = random_->next(100);
            if (r1 > 98) k3_ = 3;
            else if (r1 > 95) k3_ = 2;
            else if (r1 > 80) k3_ = 1;

            k9_ += k3_;
            b3_ = 0;

            if (random_->next(100) > 96) b3_ = 1;

            b9_ += b3_;

            int code = k3_ * 100 + b3_ * 10 + random_->next(8);
            galaxy_.setQuadrantCode(i, j, code);
        }
    }

    if (k9_ > t9_) t9_ = k9_ + 1;

    if (b9_ == 0) {
        if (galaxy_.quadrantCode(ship_.quadrantX(), ship_.quadrantY()) < 200) {
            int code = galaxy_.quadrantCode(ship_.quadrantX(), ship_.quadrantY()) + 100;
            galaxy_.setQuadrantCode(ship_.quadrantX(), ship_.quadrantY(), code);
            k9_++;
        }
        int code = galaxy_.quadrantCode(ship_.quadrantX(), ship_.quadrantY()) + 10;
        galaxy_.setQuadrantCode(ship_.quadrantX(), ship_.quadrantY(), code);
        b9_++;

        ship_.setQuadrant(random_->next(8), random_->next(8));
    }

    k7_ = k9_;

    const char* sX = "s";
    const char* sX0 = "are";
    if (b9_ == 1) {
        sX = "";
        sX0 = "is";
    }

    char line[256];
    snprintf(line, sizeof(line),
             "Your orders are as follows:\n\n"
             "   Destroy the %d Klingon warships which have invaded\n"
             " the galaxy before they can attack Federation Headquarters\n"
             " on stardate %d. This gives you %d days. There %s\n"
             " %d starbase%s in the galaxy for resupplying your ship.\n\n",
             k9_, t0_ + t9_, t9_, sX0, b9_, sX);
    display_->writeln(line);

    display_->write("Hit any key to accept command. ");
    char dummy[16];
    input_->readLine(dummy, (int)sizeof(dummy));
    display_->writeln("");
}

void Game::insertInQuadrant(const char* code) {
    // Map code to content enum
    Quadrant::Content content = Quadrant::kEmpty;
    if (strcmp(code, kEntCode) == 0) content = Quadrant::kEnterprise;
    else if (strcmp(code, kKlingonCode) == 0) content = Quadrant::kKlingon;
    else if (strcmp(code, kStarbaseCode) == 0) content = Quadrant::kStarbase;
    else if (strcmp(code, kStarCode) == 0) content = Quadrant::kStar;

    quadrant_.setContent(z1_, z2_, content);
}

void Game::courseControl() {
    char buffer[256];
    double c1;
    const char* sX = "8";

    display_->write("Course (0-9): ");
    int len = input_->readLine(buffer, (int)sizeof(buffer));
    if (len < 0) return;
    display_->writeln("");

    c1 = atof(buffer);

    if (c1 == 9.0) c1 = 1.0;

    if (c1 < 0.0 || c1 > 9.0) {
        display_->writeln("Lt. Sulu roports:");
        display_->writeln("  Incorrect course data, sir!\n");
        return;
    }

    if (ship_.deviceDamage(Device::kWarpEngines) < 0.0) {
        sX = "0.2";
    }

    display_->write("Warp Factor (0-");
    display_->write(sX);
    display_->writeln("): ");

    len = input_->readLine(buffer, (int)sizeof(buffer));
    if (len < 0) return;
    display_->writeln("");

    double w1 = atof(buffer);

    if (ship_.deviceDamage(Device::kWarpEngines) < 0.0 && w1 > 0.21) {
        display_->writeln("Warp Engines are damaged. ");
        display_->writeln("Maximum speed = Warp 0.2.\n");
        return;
    }

    if (w1 <= 0.0) return;

    if (w1 > 8.1) {
        display_->writeln("Chief Engineer Scott reports:");
        char line[128];
        snprintf(line, sizeof(line), "  The engines won't take warp %4.1f!\n\n", w1);
        display_->writeln(line);
        return;
    }

    int n = cint(w1 * 8.0);

    if (ship_.energy() - n < 0) {
        display_->writeln("Engineering reports:");
        display_->writeln("  Insufficient energy available for maneuvering");
        display_->writeln("  at warp ");
        char line[128];
        snprintf(line, sizeof(line), "%4.1f!\n\n", w1);
        display_->writeln(line);

        if (ship_.shields() >= n && ship_.deviceDamage(Device::kShieldControl) >= 0.0) {
            char line2[128];
            snprintf(line2, sizeof(line2),
                     "Deflector Control Room acknowledges:\n  %d units of energy presently deployed to shields.\n\n",
                     ship_.shields());
            display_->writeln(line2);
        }
        return;
    }

    klingonsMove();
    repairDamage();

    // Remove Enterprise from old sector
    z1_ = cint(ship_.sectorX());
    z2_ = cint(ship_.sectorY());
    strcpy(currentCode_, kEmptyCode);
    insertInQuadrant(kEmptyCode);

    // Compute movement vector from course table (1-based, index c..c+1)
    static const int cx[10] = {0, 0, -1, -1, -1, 0, 1, 1, 1, 0};
    static const int cy[10] = {0, 1, 1, 1, 0, -1, -1, -1, 0, 1};
    int c2 = (int)c1;
    double x1 = (double)cx[c2] + ((double)cx[c2 + 1] - (double)cx[c2]) * (c1 - (double)c2);
    double x2 = (double)cy[c2] + ((double)cy[c2 + 1] - (double)cy[c2]) * (c1 - (double)c2);

    double x = ship_.sectorX();
    double y = ship_.sectorY();
    int q4 = ship_.quadrantX();
    int q5 = ship_.quadrantY();
    (void)q4;
    (void)q5;

    for (int i = 1; i <= n; i++) {
        x = x + x1;
        y = y + x2;

        z1_ = cint(x);
        z2_ = cint(y);

        if (z1_ < 1 || z1_ >= 9 || z2_ < 1 || z2_ >= 9) {
            exceedQuadrantLimits();
            completeManeuver();
            return;
        }

        stringCompare();
        if (z3_ != 1) { // Sector not empty
            x = x - x1;
            y = y - x2;
            char line[128];
            snprintf(line, sizeof(line),
                     "Warp Engines shut down at sector %d, %d due to bad navigation.\n\n",
                     z1_, z2_);
            display_->writeln(line);
            i = n + 1;
        }
    }

    ship_.setSector(x, y);
    completeManeuver();
}

void Game::completeManeuver() {
    z1_ = cint(ship_.sectorX());
    z2_ = cint(ship_.sectorY());
    strcpy(currentCode_, kEntCode);
    insertInQuadrant(kEntCode);

    maneuverEnergy();

    double t8 = 1.0;
    t_ = t_ + t8;

    double endTime = (double)(t0_ + t9_);
    if (t_ > endTime) {
        endOfTime();
        return;
    }

    shortRangeScan();
}

void Game::exceedQuadrantLimits() {
    int x5 = 0;

    // Compute absolute position in galaxy (8 sectors per quadrant)
    double x = (8.0 * (double)ship_.quadrantX()) + ship_.sectorX();
    double y = (8.0 * (double)ship_.quadrantY()) + ship_.sectorY();

    int q1 = cint(x / 8.0);
    int q2 = cint(y / 8.0);

    double s1 = x - (double)(q1 * 8);
    double s2 = y - (double)(q2 * 8);

    if (cint(s1) == 0) {
        q1 = q1 - 1;
        s1 = s1 + 8.0;
    }
    if (cint(s2) == 0) {
        q2 = q2 - 1;
        s2 = s2 + 8.0;
    }

    if (q1 < 1) { x5 = 1; q1 = 1; s1 = 1.0; }
    if (q1 > 8) { x5 = 1; q1 = 8; s1 = 8.0; }
    if (q2 < 1) { x5 = 1; q2 = 1; s2 = 1.0; }
    if (q2 > 8) { x5 = 1; q2 = 8; s2 = 8.0; }

    if (x5 == 1) {
        display_->writeln("LT. Uhura reports:");
        display_->writeln("  Message from Starfleet Command:");
        display_->writeln("");
        display_->writeln("  Permission to attempt crossing of galactic perimeter");
        display_->writeln("  is hereby *denied*. Shut down your engines.");
        display_->writeln("Chief Engineer Scott reports:");
        char line[128];
        snprintf(line, sizeof(line),
                 "  Warp Engines shut down at sector %d, %d of quadrant %d, %d.\n\n",
                 cint(s1), cint(s2), q1, q2);
        display_->writeln(line);
    }

    maneuverEnergy();

    double endTime = (double)(t0_ + t9_);
    if (t_ > endTime) {
        endOfTime();
        return;
    }

    t_ = t_ + 1.0;
    newQuadrant();
}

void Game::maneuverEnergy() {
    // Approximate the number of sectors traveled as 1.
    int n = 1;
    ship_.addEnergy(-n - 10);

    if (ship_.energy() >= 0) return;

    display_->writeln("Shield Control supplies energy to complete maneuver.\n");

    int s = ship_.shields() + ship_.energy();
    ship_.setEnergy(0);
    ship_.setShields(s);
    if (ship_.shields() <= 0) ship_.setShields(0);
}

void Game::shortRangeScan() {
    int i, j;

    const char* sC = "GREEN";
    if (ship_.energy() < Ship::kStartingEnergy * 0.1) sC = "YELLOW";
    if (k3_ > 0) sC = "*RED*";

    d0_ = 0;

    // Check for docking (adjacent to starbase)
    for (i = (int)(ship_.sectorX() - 1); i <= (int)(ship_.sectorX() + 1); i++) {
        for (j = (int)(ship_.sectorY() - 1); j <= (int)(ship_.sectorY() + 1); j++) {
            if (i >= 1 && i <= 8 && j >= 1 && j <= 8) {
                if (quadrant_.contentAt(i, j) == Quadrant::kStarbase) {
                    d0_ = 1;
                    sC = "DOCKED";
                    ship_.setEnergy(Ship::kStartingEnergy);
                    ship_.setTorpedoes(Ship::kStartingTorpedoes);
                    display_->writeln("Shields dropped for docking purposes.");
                    ship_.setShields(0);
                }
            }
        }
    }

    if (ship_.deviceDamage(Device::kShortRangeSensors) < 0.0) {
        display_->writeln("*** Short Range Sensors are out ***");
        return;
    }

    // Build the quadrant display once
    char qbuf[196];
    quadrant_.render(qbuf, (int)sizeof(qbuf));

    char line[256];
    display_->writeln("------------------------");

    for (i = 0; i < 8; i++) {
        // Print one row of the quadrant (24 chars) and its status field as one
        // complete line. Writing the two pieces with separate PUT_STRING calls
        // left a stray status character at the join on some displays.
        char row[25];
        for (j = 0; j < 24; j++) row[j] = qbuf[i * 24 + j];
        row[24] = '\0';

        char output[128];
        switch (i) {
            case 0:
                snprintf(output, sizeof(output), "%s    Stardate            %d",
                         row, (int)t_);
                break;
            case 1:
                snprintf(output, sizeof(output), "%s    Condition           %s",
                         row, sC);
                break;
            case 2:
                snprintf(output, sizeof(output), "%s    Quadrant            %d, %d",
                         row, ship_.quadrantX(), ship_.quadrantY());
                break;
            case 3:
                snprintf(output, sizeof(output), "%s    Sector              %d, %d",
                         row, cint(ship_.sectorX()), cint(ship_.sectorY()));
                break;
            case 4:
                snprintf(output, sizeof(output), "%s    Photon Torpedoes    %d",
                         row, ship_.torpedoes());
                break;
            case 5:
                snprintf(output, sizeof(output), "%s    Total Energy        %d",
                         row, ship_.energy() + ship_.shields());
                break;
            case 6:
                snprintf(output, sizeof(output), "%s    Shields             %d",
                         row, ship_.shields());
                break;
            default:
                snprintf(output, sizeof(output), "%s    Klingons Remaining  %d",
                         row, k9_);
                break;
        }
        display_->writeln(output);
    }
    display_->writeln("------------------------\n");
}

void Game::longRangeScan() {
    if (ship_.deviceDamage(Device::kLongRangeSensors) < 0.0) {
        display_->writeln("Long Range Sensors are inoperable.");
        return;
    }

    char line[128];
    snprintf(line, sizeof(line), "Long Range Scan for Quadrant %d, %d\n\n",
             ship_.quadrantX(), ship_.quadrantY());
    display_->writeln(line);

    int i, j;
    for (i = ship_.quadrantX() - 1; i <= ship_.quadrantX() + 1; i++) {
        display_->writeln("--------------------:");
        for (j = ship_.quadrantY() - 1; j <= ship_.quadrantY() + 1; j++) {
            if (i > 0 && i <= 8 && j > 0 && j <= 8) {
                int code = galaxy_.quadrantCode(i, j);
                galaxy_.setRecordCode(i, j, code);
                snprintf(line, sizeof(line), " %3.3d :", code);
                display_->write(line);
            } else {
                display_->write(" *** :");
            }
        }
        display_->writeln("");
    }
    display_->writeln("--------------------\n");
}

void Game::phaserControl() {
    if (ship_.deviceDamage(Device::kPhaserControl) < 0.0) {
        display_->writeln("Phasers Inoperative\n");
        return;
    }

    if (k3_ <= 0) {
        display_->writeln("Science Officer Spock reports:");
        display_->writeln("  'Sensors show no enemy ships in this quadrant'\n");
        return;
    }

    if (ship_.deviceDamage(Device::kLibraryComputer) < 0.0) {
        display_->writeln("Computer failure hampers accuracy.\n");
    }

    display_->writeln("Phasers locked on target;");
    char line[128];
    snprintf(line, sizeof(line), "Energy available = %d units\n\n", ship_.energy());
    display_->writeln(line);

    display_->write("Number of units to fire: ");
    char buffer[256];
    int len = input_->readLine(buffer, (int)sizeof(buffer));
    if (len < 0) return;
    display_->writeln("");

    int iEnergy = atoi(buffer);
    if (iEnergy <= 0) return;

    if (ship_.energy() - iEnergy < 0) {
        display_->writeln("Not enough energy available.\n");
        return;
    }

    ship_.addEnergy(-iEnergy);

    if (ship_.deviceDamage(Device::kLibraryComputer) < 0.0) {
        iEnergy = (int)((double)iEnergy * random_->fraction());
    }

    int h1 = iEnergy / k3_;

    for (int i = 1; i <= 3; i++) {
        if (klingons_[i].power() > 0) {
            // distance to klingon
            double dx = (double)klingons_[i].sectorX() - ship_.sectorX();
            double dy = (double)klingons_[i].sectorY() - ship_.sectorY();
            int dist = (int)sqrt(dx * dx + dy * dy);
            if (dist == 0) dist = 1;
            int h = (int)((double)h1 / (double)dist * (random_->fraction() + 2.0));

            if (h <= (int)(0.15 * (double)klingons_[i].power())) {
                display_->writeln("Sensors show no damage to enemy at ");
                char line2[128];
                snprintf(line2, sizeof(line2), "  %d, %d\n\n",
                         klingons_[i].sectorX(), klingons_[i].sectorY());
                display_->writeln(line2);
            } else {
                klingons_[i].reducePower(h);
                char line2[128];
                snprintf(line2, sizeof(line2),
                         "%d unit hit on Klingon at sector %d, %d\n",
                         h, klingons_[i].sectorX(), klingons_[i].sectorY());
                display_->writeln(line2);

                if (klingons_[i].power() <= 0) {
                    display_->writeln("*** Klingon Destroyed ***\n");
                    k3_--;
                    k9_--;
                    z1_ = klingons_[i].sectorX();
                    z2_ = klingons_[i].sectorY();
                    strcpy(currentCode_, kEmptyCode);
                    insertInQuadrant(kEmptyCode);
                    klingons_[i].destroy();

                    int code = galaxy_.quadrantCode(ship_.quadrantX(), ship_.quadrantY());
                    code = code - 100;
                    galaxy_.setQuadrantCode(ship_.quadrantX(), ship_.quadrantY(), code);
                    galaxy_.setRecordCode(ship_.quadrantX(), ship_.quadrantY(), code);

                    if (k9_ <= 0) {
                        wonGame();
                        return;
                    }
                } else {
                    char line3[128];
                    snprintf(line3, sizeof(line3),
                             "   (Sensors show %d units remaining.)\n\n", klingons_[i].power());
                    display_->writeln(line3);
                }
            }
        }
    }

    klingonsShoot();
}

void Game::photonTorpedoes() {
    if (ship_.torpedoes() <= 0) {
        display_->writeln("All photon torpedoes expended");
        return;
    }

    if (ship_.deviceDamage(Device::kPhotonTubes) < 0.0) {
        display_->writeln("Photon Tubes not operational");
        return;
    }

    char buffer[256];
    double c1 = 0.0;
    for (;;) {
        display_->write("Course (0-9): ");
        int len = input_->readLine(buffer, (int)sizeof(buffer));
        if (len < 0) return;
        display_->writeln("");

        if (len == 0) {
            display_->writeln("Enter a course between 1 and 9.");
            continue;
        }

        c1 = atof(buffer);
        if (c1 == 9.0) c1 = 1.0;

        if (c1 < 1.0 || c1 > 9.0) {
            display_->writeln("Ensign Chekov roports:");
            display_->writeln("  Incorrect course data, sir!\n");
            continue;
        }
        break;
    }

    ship_.addEnergy(-2);
    ship_.addTorpedoes(-1);

    int c2 = (int)c1;
    static const int cx[10] = {0, 0, -1, -1, -1, 0, 1, 1, 1, 0};
    static const int cy[10] = {0, 1, 1, 1, 0, -1, -1, -1, 0, 1};
    double x1 = (double)cx[c2] + ((double)cx[c2 + 1] - (double)cx[c2]) * (c1 - (double)c2);
    double x2 = (double)cy[c2] + ((double)cy[c2 + 1] - (double)cy[c2]) * (c1 - (double)c2);

    double x = ship_.sectorX() + x1;
    double y = ship_.sectorY() + x2;

    int x3 = cint(x);
    int y3 = cint(y);

    int x5 = 0;
    (void)x5;

    display_->writeln("Torpedo Track:");

    while (x3 >= 1 && x3 <= 8 && y3 >= 1 && y3 <= 8) {
        char line[128];
        snprintf(line, sizeof(line), "    %d, %d\n", x3, y3);
        display_->writeln(line);

        z1_ = x3;
        z2_ = y3;
        stringCompare();

        if (z3_ == 0) {
            torpedoHit();
            klingonsShoot();
            return;
        }

        x = x + x1;
        y = y + x2;
        x3 = cint(x);
        y3 = cint(y);
    }

    display_->writeln("Torpedo Missed\n");

    klingonsShoot();
}

void Game::torpedoHit() {
    int x3 = z1_;
    int y3 = z2_;

    z3_ = 0;
    strcpy(currentCode_, kStarCode);
    insertInQuadrant(kStarCode);
    stringCompare();
    if (z3_ == 1) {
        char line[128];
        snprintf(line, sizeof(line), "Star at %d, %d absorbed torpedo energy.\n\n", x3, y3);
        display_->writeln(line);
        return;
    }

    strcpy(currentCode_, kKlingonCode);
    insertInQuadrant(kKlingonCode);
    stringCompare();
    if (z3_ == 1) {
        display_->writeln("*** Klingon Destroyed ***\n");
        k3_--;
        k9_--;
        if (k9_ <= 0) {
            wonGame();
            return;
        }
        for (int i = 0; i <= 3; i++) {
            if (x3 == klingons_[i].sectorX() && y3 == klingons_[i].sectorY()) {
                klingons_[i].destroy();
            }
        }
    }

    strcpy(currentCode_, kStarbaseCode);
    insertInQuadrant(kStarbaseCode);
    stringCompare();
    if (z3_ == 1) {
        display_->writeln("*** Starbase Destroyed ***");
        b3_--;
        b9_--;
        if (b9_ <= 0 && k9_ <= (int)(t_ - t0_ - t9_)) {
            display_->writeln("That does it, Captain!!");
            display_->writeln("You are hereby relieved of command");
            display_->writeln("and sentanced to 99 stardates of hard");
            display_->writeln("labor on Cygnus 12!!");
            resignCommand();
            return;
        }
        display_->writeln("Starfleet Command reviewing your record to consider");
        display_->writeln("court martial!\n");
        d0_ = 0; // Undock
    }

    z1_ = x3;
    z2_ = y3;
    strcpy(currentCode_, kEmptyCode);
    insertInQuadrant(kEmptyCode);

    int code = (k3_ * 100) + (b3_ * 10) + s3_;
    galaxy_.setQuadrantCode(ship_.quadrantX(), ship_.quadrantY(), code);
    galaxy_.setRecordCode(ship_.quadrantX(), ship_.quadrantY(), code);
}

void Game::damageControl() {
    if (ship_.deviceDamage(Device::kDamageControl) < 0.0) {
        display_->writeln("Damage Control report not available.");

        if (d0_ == 0) return;

        double d3 = 0.0;
        for (int i = 1; i <= 8; i++) {
            if (ship_.deviceDamage(i) < 0.0) d3 = d3 + 0.1;
        }
        if (d3 == 0.0) return;

        d3 = d3 + d4_;
        if (d3 >= 1.0) d3 = 0.9;

        char line[128];
        snprintf(line, sizeof(line),
                 "\nTechnicians standing by to effect repairs to your ship;\n"
                 "Estimated time to repair: %4.2f stardates.\n"
                 "Will you authorize the repair order (Y/N)? ",
                 d3);
        display_->write(line);

        char buffer[256];
        int len = input_->readLine(buffer, (int)sizeof(buffer));
        if (len < 0) return;
        display_->writeln("");

        if (buffer[0] == 'Y' || buffer[0] == 'y') {
            for (int i = 1; i <= 8; i++) {
                if (ship_.deviceDamage(i) < 0.0) {
                    ship_.setDeviceDamage(i, 0.0);
                }
            }
            t_ = t_ + d3 + 0.1;
        }
    }

    display_->writeln("Device            State of Repair  (0.00 = fully operational)");

    for (int r1 = 1; r1 <= 8; r1++) {
        const char* name = "";
        switch (r1) {
            case Device::kWarpEngines: name = "Warp Engines"; break;
            case Device::kShortRangeSensors: name = "Short Range Sensors"; break;
            case Device::kLongRangeSensors: name = "Long Range Sensors"; break;
            case Device::kPhaserControl: name = "Phaser Control"; break;
            case Device::kPhotonTubes: name = "Photon Tubes"; break;
            case Device::kDamageControl: name = "Damage Control"; break;
            case Device::kShieldControl: name = "Shield Control"; break;
            case Device::kLibraryComputer: name = "Library-Computer"; break;
        }
        display_->write(name);
        int pad = 25 - (int)strlen(name);
        for (int i = 1; i < pad; i++) display_->write(" ");
        char line[32];
        snprintf(line, sizeof(line), "%4.2f\n", ship_.deviceDamage(r1));
        display_->write(line);
    }
    display_->writeln("");
}

void Game::shieldControl() {
    if (ship_.deviceDamage(Device::kShieldControl) < 0.0) {
        display_->writeln("Shield Control inoperable");
        return;
    }

    char line[128];
    snprintf(line, sizeof(line), "Energy available = %d\n\n", ship_.energy() + ship_.shields());
    display_->writeln(line);

    char buffer[256];
    for (;;) {
        display_->write("Input number of units to shields: ");
        int len = input_->readLine(buffer, (int)sizeof(buffer));
        if (len < 0) return;
        display_->writeln("");

        if (len == 0) {
            display_->writeln("Enter a shield value (0 keeps the current shields).");
            continue;
        }

        int i = atoi(buffer);
        if (i < 0) {
            display_->writeln("Shield Control Reports:");
            display_->writeln("  'That is not a valid shield value.'");
            display_->writeln("<Shields Unchanged>\n");
            return;
        }
        if (i == ship_.shields()) {
            display_->writeln("<Shields Unchanged>\n");
            return;
        }

        if (i >= ship_.energy() + ship_.shields()) {
            display_->writeln("Shield Control Reports:");
            display_->writeln("  'This is not the Federation Treasury.'");
            display_->writeln("<Shields Unchanged>\n");
            return;
        }

        ship_.setEnergy(ship_.energy() + ship_.shields() - i);
        ship_.setShields(i);

        display_->writeln("Deflector Control Room report:");
        snprintf(line, sizeof(line), "  'Shields now at %d units per your command.'\n\n", ship_.shields());
        display_->writeln(line);
        return;
    }
}

void Game::libraryComputer() {
    LibraryComputer computer;
    computer.run(*this, *display_, *input_);
}

void Game::galacticRecord(Display& display) {
    char line[128];
    int x, y;

    snprintf(line, sizeof(line),
             "\n     Computer Record of Galaxy for Quadrant %d,%d\n\n",
             ship_.quadrantX(), ship_.quadrantY());
    display.writeln(line);
    display.writeln("     1     2     3     4     5     6     7     8");

    for (x = 1; x <= Galaxy::kSize; x++) {
        display.writeln("   ----- ----- ----- ----- ----- ----- ----- -----");
        snprintf(line, sizeof(line), "%d", x);
        display.write(line);
        for (y = 1; y <= Galaxy::kSize; y++) {
            display.write("   ");
            int code = galaxy_.recordCode(x, y);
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

void Game::statusReport(Display& display) {
    char line[128];
    const char* sX = (k9_ > 1) ? "s" : "";

    display.writeln("   Status Report:");
    display.writeln("");

    snprintf(line, sizeof(line), "Klingon%s Left: %d", sX, k9_);
    display.writeln(line);

    double remaining = 0.1 * (double)cint((endOfTimeStardate() - t_) * 10.0);
    snprintf(line, sizeof(line), "Mission must be completed in %4.1f stardates", remaining);
    display.writeln(line);

    if (b9_ < 1) {
        display.writeln("Your stupidity has left you on your own in the galaxy");
        display.writeln(" -- you have no starbases left!");
    } else {
        const char* sbX = "s";
        if (b9_ < 2) sbX = "";
        snprintf(line, sizeof(line),
                 "The Federation is maintaining %d starbase%s in the galaxy",
                 b9_, sbX);
        display.writeln(line);
    }
    display.writeln("");
}

void Game::torpedoData(Display& display) {
    if (k3_ <= 0) {
        display.writeln("Science Officer Spock reports:");
        display.writeln("  'Sensors show no enemy ships in this quadrant.'\n");
        return;
    }

    char line[128];
    const char* sX = (k3_ > 1) ? "s" : "";
    snprintf(line, sizeof(line),
             "From Enterprise to Klingon battlecruiser%s:\n\n", sX);
    display.writeln(line);

    for (int i = 1; i <= 3; i++) {
        if (klingons_[i].power() > 0) {
            setNavData((double)klingons_[i].sectorX(), (double)klingons_[i].sectorY(),
                       ship_.sectorX(), ship_.sectorY());
            computeVector(display);
        }
    }
}

void Game::navData(Display& display) {
    if (b3_ <= 0) {
        display.writeln("Mr. Spock reports,");
        display.writeln("  'Sensors show no starbases in this quadrant.'\n");
        return;
    }

    setNavData((double)quadrant_.starbaseX(), (double)quadrant_.starbaseY(),
               ship_.sectorX(), ship_.sectorY());
    computeVector(display);
}

void Game::setNavData(double x, double y, double c1, double a) {
    navX_ = x;
    navY_ = y;
    navC1_ = c1;
    navA_ = a;
}

void Game::computeVector(Display& display) {
    double x = navX_ - navA_;
    double a = navC1_ - navX_;

    if (x <= 0.0) {
        if (a > 0.0) {
            navC1_ = 3.0;
            sub2(display);
            return;
        } else {
            navC1_ = 5.0;
            sub1(display);
            return;
        }
    } else if (a < 0.0) {
        navC1_ = 7.0;
        sub2(display);
        return;
    } else {
        navC1_ = 1.0;
        sub1(display);
        return;
    }
}

void Game::sub1(Display& display) {
    double x = fabs(navX_ - navA_);
    double a = fabs(navC1_ - navX_);

    char line[128];
    if (a <= x) {
        snprintf(line, sizeof(line), "  DIRECTION = %4.2f\n", navC1_ + (a / x));
    } else {
        snprintf(line, sizeof(line), "  DIRECTION = %4.2f\n", navC1_ + (((a * 2.0) - x) / a));
    }
    display.writeln(line);

    double dist = (x > a) ? x : a;
    snprintf(line, sizeof(line), "  DISTANCE = %4.2f\n\n", dist);
    display.writeln(line);
}

void Game::sub2(Display& display) {
    double x = fabs(navX_ - navA_);
    double a = fabs(navC1_ - navX_);

    char line[128];
    if (a >= x) {
        snprintf(line, sizeof(line), "  DIRECTION = %4.2f\n", navC1_ + (x / a));
    } else {
        snprintf(line, sizeof(line), "  DIRECTION = %4.2f\n", navC1_ + (((x * 2.0) - a) / x));
    }
    display.writeln(line);

    double dist = (x > a) ? x : a;
    snprintf(line, sizeof(line), "  DISTANCE = %4.2f\n\n", dist);
    display.writeln(line);
}

void Game::endOfTime() {
    display_->writeln("");
    char line[128];
    snprintf(line, sizeof(line), "It is stardate %d.\n\n", (int)t_);
    display_->writeln(line);
    resignCommand();
}

void Game::resignCommand() {
    display_->writeln("");
    char line[128];
    snprintf(line, sizeof(line),
             "There were %d Klingon Battlecruisers left at the end of your mission.\n\n",
             k9_);
    display_->writeln(line);
    endOfGame();
}

void Game::wonGame() {
    display_->writeln("Congradulations, Captain!  The last Klingon Battle Cruiser");
    display_->writeln("menacing the Federation has been destoyed.\n");

    if (t_ - t0_ > 0.0) {
        double ratio = (double)k7_ / (t_ - t0_);
        double rating = 1000.0 * ratio * ratio;
        char line[128];
        snprintf(line, sizeof(line), "Your efficiency rating is %4.2f\n", rating);
        display_->writeln(line);
    }

    endOfGame();
}

void Game::endOfGame() {
    display_->writeln("The Federation is in need of a new starship commander");
    display_->writeln(" for a similar mission.");
    display_->write("If there is a volunteer, let him step forward and");
    display_->write(" enter 'aye': ");

    char buffer[256];
    int len = input_->readLine(buffer, (int)sizeof(buffer));
    if (len < 0) return;
    display_->writeln("");

    if (strncmp(buffer, "aye", 3) == 0) {
        newGame();
    }
}

void Game::klingonsMove() {
    for (int i = 1; i <= 3; i++) {
        if (klingons_[i].power() > 0) {
            z1_ = klingons_[i].sectorX();
            z2_ = klingons_[i].sectorY();
            strcpy(currentCode_, kEmptyCode);
            insertInQuadrant(kEmptyCode);

            findEmptyPlace();

            klingons_[i].setPosition(z1_, z2_);
            strcpy(currentCode_, kKlingonCode);
            insertInQuadrant(kKlingonCode);
        }
    }

    klingonsShoot();
}

void Game::klingonsShoot() {
    if (k3_ <= 0) return;

    if (d0_ != 0) {
        display_->writeln("Starbase shields protect the Enterprise\n");
        return;
    }

    for (int i = 1; i <= 3; i++) {
        if (klingons_[i].power() > 0) {
            double dx = (double)klingons_[i].sectorX() - ship_.sectorX();
            double dy = (double)klingons_[i].sectorY() - ship_.sectorY();
            int dist = (int)sqrt(dx * dx + dy * dy);
            if (dist == 0) dist = 1;
            int h = (int)(((double)klingons_[i].power() / (double)dist) * (2.0 + random_->fraction()));

            ship_.setShields(ship_.shields() - h);

            int newPower = (int)((double)klingons_[i].power() / (3.0 + random_->fraction()));
            klingons_[i].setPower(newPower);

            char line[128];
            snprintf(line, sizeof(line),
                     "%d unit hit on Enterprise from sector %d, %d\n",
                     h, klingons_[i].sectorX(), klingons_[i].sectorY());
            display_->writeln(line);

            if (ship_.shields() <= 0) {
                ship_.setShields(0);
                display_->writeln("");
                display_->writeln("The Enterprise has been destroyed. ");
                display_->writeln("The Federation will be conquered.\n");
                endOfTime();
                return;
            }

            snprintf(line, sizeof(line), "    <Shields down to %d units>\n\n", ship_.shields());
            display_->writeln(line);

            if (h >= 20) {
                if (random_->fraction() <= 0.6 || ((double)h / (double)ship_.shields()) > 0.2) {
                    int r1 = random_->next(8);
                    double dmg = ship_.deviceDamage(r1) - ((double)h / (double)ship_.shields()) - (0.5 * random_->fraction());
                    ship_.setDeviceDamage(r1, dmg);

                    const char* name = "";
                    switch (r1) {
                        case Device::kWarpEngines: name = "Warp Engines"; break;
                        case Device::kShortRangeSensors: name = "Short Range Sensors"; break;
                        case Device::kLongRangeSensors: name = "Long Range Sensors"; break;
                        case Device::kPhaserControl: name = "Phaser Control"; break;
                        case Device::kPhotonTubes: name = "Photon Tubes"; break;
                        case Device::kDamageControl: name = "Damage Control"; break;
                        case Device::kShieldControl: name = "Shield Control"; break;
                        case Device::kLibraryComputer: name = "Library-Computer"; break;
                    }
                    display_->writeln("Damage Control reports");
                    snprintf(line, sizeof(line), "   '%s' damaged by hit\n\n", name);
                    display_->writeln(line);
                }
            }
        }
    }
}

void Game::repairDamage() {
    double d6 = 0.1; // small repair factor (warp factor not tracked)

    for (int i = 1; i <= 8; i++) {
        if (ship_.deviceDamage(i) < 0.0) {
            double val = ship_.deviceDamage(i) + d6;
            if (val > -0.1 && val < 0.0) val = -0.1;
            ship_.setDeviceDamage(i, val);

            if (ship_.deviceDamage(i) >= 0.0) {
                if (d1_ != 1) d1_ = 1;
                display_->writeln("Damage Control report:");
                const char* name = "";
                switch (i) {
                    case Device::kWarpEngines: name = "Warp Engines"; break;
                    case Device::kShortRangeSensors: name = "Short Range Sensors"; break;
                    case Device::kLongRangeSensors: name = "Long Range Sensors"; break;
                    case Device::kPhaserControl: name = "Phaser Control"; break;
                    case Device::kPhotonTubes: name = "Photon Tubes"; break;
                    case Device::kDamageControl: name = "Damage Control"; break;
                    case Device::kShieldControl: name = "Shield Control"; break;
                    case Device::kLibraryComputer: name = "Library-Computer"; break;
                }
                char line[128];
                snprintf(line, sizeof(line), "    %s repair completed\n\n", name);
                display_->writeln(line);
            }
        }
    }

    if (random_->fraction() <= 0.2) {
        int r1 = random_->next(8);
        if (random_->fraction() < 0.6) {
            double dmg = ship_.deviceDamage(r1) - (random_->fraction() * 5.0 + 1.0);
            ship_.setDeviceDamage(r1, dmg);
            display_->writeln("Damage Control report:");
            const char* name = "";
            switch (r1) {
                case Device::kWarpEngines: name = "Warp Engines"; break;
                case Device::kShortRangeSensors: name = "Short Range Sensors"; break;
                case Device::kLongRangeSensors: name = "Long Range Sensors"; break;
                case Device::kPhaserControl: name = "Phaser Control"; break;
                case Device::kPhotonTubes: name = "Photon Tubes"; break;
                case Device::kDamageControl: name = "Damage Control"; break;
                case Device::kShieldControl: name = "Shield Control"; break;
                case Device::kLibraryComputer: name = "Library-Computer"; break;
            }
            char line[128];
            snprintf(line, sizeof(line), "    %s damaged\n\n", name);
            display_->writeln(line);
        } else {
            double dmg = ship_.deviceDamage(r1) + (random_->fraction() * 3.0 + 1.0);
            ship_.setDeviceDamage(r1, dmg);
            display_->writeln("Damage Control report:");
            const char* name = "";
            switch (r1) {
                case Device::kWarpEngines: name = "Warp Engines"; break;
                case Device::kShortRangeSensors: name = "Short Range Sensors"; break;
                case Device::kLongRangeSensors: name = "Long Range Sensors"; break;
                case Device::kPhaserControl: name = "Phaser Control"; break;
                case Device::kPhotonTubes: name = "Photon Tubes"; break;
                case Device::kDamageControl: name = "Damage Control"; break;
                case Device::kShieldControl: name = "Shield Control"; break;
                case Device::kLibraryComputer: name = "Library-Computer"; break;
            }
            char line[128];
            snprintf(line, sizeof(line), "    %s state of repair improved\n\n", name);
            display_->writeln(line);
        }
    }
}

void Game::findEmptyPlace() {
    do {
        z1_ = random_->next(8);
        z2_ = random_->next(8);

        strcpy(currentCode_, kEmptyCode);
        insertInQuadrant(kEmptyCode);
        stringCompare();
    } while (z3_ == 0);

    z3_ = 0;
}

void Game::stringCompare() {
    z1_ = (int)(z1_ + 0.5);
    z2_ = (int)(z2_ + 0.5);

    // Check if the content at z1,z2 matches the current code.
    Quadrant::Content content = quadrant_.contentAt(z1_, z2_);
    bool match = false;
    if (strcmp(currentCode_, kEmptyCode) == 0) match = (content == Quadrant::kEmpty);
    else if (strcmp(currentCode_, kEntCode) == 0) match = (content == Quadrant::kEnterprise);
    else if (strcmp(currentCode_, kKlingonCode) == 0) match = (content == Quadrant::kKlingon);
    else if (strcmp(currentCode_, kStarbaseCode) == 0) match = (content == Quadrant::kStarbase);
    else if (strcmp(currentCode_, kStarCode) == 0) match = (content == Quadrant::kStar);

    z3_ = match ? 1 : 0;
}

void Game::quadrantName(int x, int y, char* buffer, int capacity) {
    static const char* quadName[] = {"", "Antares", "Rigel", "Procyon", "Vega",
        "Canopus", "Altair", "Sagittarius", "Pollux", "Sirius", "Deneb", "Capella",
        "Betelgeuse", "Aldebaran", "Regulus", "Arcturus", "Spica"};
    static const char* sectName[] = {"", " I", " II", " III", " IV"};

    if (buffer == 0 || capacity <= 0) return;

    if (x < 1 || x > 8 || y < 1 || y > 8) {
        strcpy(buffer, "Unknown");
        return;
    }

    const char* base = quadName[x];
    if (y <= 4) {
        strcpy(buffer, base);
    } else {
        // quad_name[x+8] for x=1..8 gives 9..16
        strcpy(buffer, quadName[x + 8]);
    }

    if (g5_ != 1) {
        int y2 = y;
        if (y2 > 4) y2 = y2 - 4;
        strcat(buffer, sectName[y2]);
    }
}
