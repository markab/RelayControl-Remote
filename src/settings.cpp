#include "settings.h"
#include <Preferences.h>

Settings settings;

static const char *NS = "remote";

void settings_load() {
    Preferences p;
    p.begin(NS, true);
    settings.tz = p.getString("tz", "GMT0BST,M3.5.0/1,M10.5.0");
    settings.brightness = p.getUChar("bright", 128);      // 50%
    settings.dimBrightness = p.getUChar("dimbr", 51);     // 20%
    settings.dimSecs = p.getUShort("dim", 15);
    settings.offMins = p.getUShort("off", 1);
    settings.soundOn = p.getBool("snd", true);
    settings.volume = p.getUChar("vol", 50);
    settings.name = p.getString("name", "");
    p.end();
    if (settings.brightness < 10) settings.brightness = 10;
    if (settings.dimBrightness < 2) settings.dimBrightness = 2;
}

void settings_save() {
    Preferences p;
    p.begin(NS, false);
    p.putString("tz", settings.tz);
    p.putUChar("bright", settings.brightness);
    p.putUChar("dimbr", settings.dimBrightness);
    p.putUShort("dim", settings.dimSecs);
    p.putUShort("off", settings.offMins);
    p.putBool("snd", settings.soundOn);
    p.putUChar("vol", settings.volume);
    p.putString("name", settings.name);
    p.end();
}
