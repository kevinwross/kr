#include "ship.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

// Round to nearest integer (the original BASIC cint: add 0.5, truncate).
static int cint(double value) {
    return (int)(value + 0.5);
}

Ship::Ship() {
    quadrantX_ = 1;
    quadrantY_ = 1;
    sectorX_ = 1.0;
    sectorY_ = 1.0;
    energy_ = kStartingEnergy;
    shields_ = 0;
    torpedoes_ = kStartingTorpedoes;
    stardate_ = 0.0;
    for (int i = 0; i < 9; ++i) {
        deviceDamage_[i] = 0.0;
    }
}

void Ship::setQuadrant(int x, int y) {
    quadrantX_ = x;
    quadrantY_ = y;
}

void Ship::setSector(double x, double y) {
    sectorX_ = x;
    sectorY_ = y;
}

void Ship::setEnergy(int value) {
    if (value < 0) value = 0;
    if (value > kStartingEnergy) value = kStartingEnergy;
    energy_ = value;
}

void Ship::setShields(int value) {
    if (value < 0) value = 0;
    shields_ = value;
}

void Ship::setTorpedoes(int value) {
    if (value < 0) value = 0;
    if (value > kStartingTorpedoes) value = kStartingTorpedoes;
    torpedoes_ = value;
}

void Ship::addEnergy(int delta) {
    setEnergy(energy_ + delta);
}

void Ship::addShields(int delta) {
    setShields(shields_ + delta);
}

void Ship::addTorpedoes(int delta) {
    setTorpedoes(torpedoes_ + delta);
}

void Ship::setStardate(double value) {
    stardate_ = value;
}

void Ship::addStardate(double delta) {
    stardate_ += delta;
}

double Ship::deviceDamage(int index) const {
    if (index < 1 || index > 8) return 0.0;
    return deviceDamage_[index];
}

void Ship::setDeviceDamage(int index, double value) {
    if (index < 1 || index > 8) return;
    deviceDamage_[index] = value;
}

void Ship::addDeviceDamage(int index, double delta) {
    if (index < 1 || index > 8) return;
    deviceDamage_[index] += delta;
}

bool Ship::isDeviceOperational(int index) const {
    return deviceDamage(index) >= 0.0;
}
