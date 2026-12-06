#include "device.h"

#include <string.h>

static const char* kDeviceNames[Device::kCount + 1] = {
    "",            // 0 unused
    "Warp Engines",            // 1
    "Short Range Sensors",     // 2
    "Long Range Sensors",      // 3
    "Phaser Control",          // 4
    "Photon Tubes",            // 5
    "Damage Control",          // 6
    "Shield Control",          // 7
    "Library-Computer"         // 8
};

Device::Device() : index_(0), name_(""), damage_(0.0) {}

void Device::setDamage(double value) {
    damage_ = value;
}

void Device::addDamage(double delta) {
    damage_ += delta;
}
