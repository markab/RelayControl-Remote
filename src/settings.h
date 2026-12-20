#pragma once
#include <Arduino.h>

// Display and sound preferences, in NVS. Doors are in doors.h, Wi-Fi networks in net.cpp.
struct DisplaySettings {
    uint8_t brightness;     // 10..255, normal screen brightness
    uint8_t dimBrightness;  // 2..255, brightness when idle
    uint16_t dimSecs;       // idle seconds before dimming; 0 = never
    uint16_t offMins;       // idle minutes before powering off; 0 = never
};

enum PowerSource : uint8_t { ON_BATTERY, PLUGGED_IN, POWER_SOURCES };

struct Settings {
    String tz;              // POSIX TZ string, e.g. "GMT0BST,M3.5.0/1,M10.5.0"
    DisplaySettings display[POWER_SOURCES];
    bool soundOn;
    uint8_t volume;         // 0-100, 5% steps
    String name;            // whose remote it is, for the start-up screen; may be empty

    PowerSource source = ON_BATTERY;   // not saved: how it is powered now
    const DisplaySettings &now() const { return display[source]; }
};

extern Settings settings;

void settings_load();
void settings_save();
