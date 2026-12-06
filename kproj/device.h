#ifndef STNG_DEVICE_H
#define STNG_DEVICE_H

// One of the Enterprise's eight devices, with a damage state.
//
// Negative damage means the device is damaged/inoperative. Zero or
// positive means operational. The damage value also encodes severity.
class Device {
public:
    enum Index {
        kWarpEngines = 1,
        kShortRangeSensors = 2,
        kLongRangeSensors = 3,
        kPhaserControl = 4,
        kPhotonTubes = 5,
        kDamageControl = 6,
        kShieldControl = 7,
        kLibraryComputer = 8,
        kCount = 8
    };

    Device();

    const char* name() const { return name_; }
    int index() const { return index_; }

    double damage() const { return damage_; }
    void setDamage(double value);
    void addDamage(double delta);
    bool operational() const { return damage_ >= 0.0; }

private:
    int index_;
    const char* name_;
    double damage_;
};

#endif
