#include "settings.h"
#include <Preferences.h>

Settings settings;

static const char *NS = "remote";

// The battery's keep the names they had when there was only one set.
struct DisplayKeys { const char *brightness, *dimBrightness, *dimSecs, *offMins; };
static const DisplayKeys KEYS[POWER_SOURCES] = {{"bright", "dimbr", "dim", "off"}, {"ubright", "udimbr", "udim", "uoff"}};
static const DisplaySettings DEFAULTS[POWER_SOURCES] = {{128, 51, 15, 1}, {128, 51, 30, 15}};   // 128: 50%, 51: 20%

void settings_load() {
    Preferences p;
    p.begin(NS, true);
    settings.tz = p.getString("tz", "GMT0BST,M3.5.0/1,M10.5.0");
    for (int i = 0; i < POWER_SOURCES; i++) {
        DisplaySettings &d = settings.display[i];
        d.brightness = max<uint8_t>(p.getUChar(KEYS[i].brightness, DEFAULTS[i].brightness), 10);
        d.dimBrightness = max<uint8_t>(p.getUChar(KEYS[i].dimBrightness, DEFAULTS[i].dimBrightness), 2);
        d.dimSecs = p.getUShort(KEYS[i].dimSecs, DEFAULTS[i].dimSecs);
        d.offMins = p.getUShort(KEYS[i].offMins, DEFAULTS[i].offMins);
    }
    settings.soundOn = p.getBool("snd", true);
    settings.volume = p.getUChar("vol", 50);
    settings.name = p.getString("name", "");
    p.end();
}

void settings_save() {
    Preferences p;
    p.begin(NS, false);
    p.putString("tz", settings.tz);
    for (int i = 0; i < POWER_SOURCES; i++) {
        const DisplaySettings &d = settings.display[i];
        p.putUChar(KEYS[i].brightness, d.brightness);
        p.putUChar(KEYS[i].dimBrightness, d.dimBrightness);
        p.putUShort(KEYS[i].dimSecs, d.dimSecs);
        p.putUShort(KEYS[i].offMins, d.offMins);
    }
    p.putBool("snd", settings.soundOn);
    p.putUChar("vol", settings.volume);
    p.putString("name", settings.name);
    p.end();
}
