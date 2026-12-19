#pragma once
#include <Arduino.h>

// New firmware over Wi-Fi, from the release manifest on the project's Pages site. Nothing
// installs by itself. Only an update signed with the project's key is downloaded, and one
// that then can't rejoin Wi-Fi is undone.

enum UpdateState : uint8_t {
    UPDATE_NOT_SET_UP,   // this firmware has no signing key to check updates with
    UPDATE_IDLE,
    UPDATE_CHECKING,
    UPDATE_UP_TO_DATE,
    UPDATE_AVAILABLE,
    UPDATE_INSTALLING,
    UPDATE_INSTALLED,    // restarting
    UPDATE_FAILED,
};

struct UpdateStatus {
    UpdateState state;
    char latest[32];     // the version offered or being installed
    int percent;         // while installing
    char error[64];      // when failed
};

void update_begin();
// From loop(). wifi: connected now. Decides whether new firmware is good, and restarts after
// an install. True once, when new firmware has just been found good.
bool update_loop(bool wifi);
void update_check();         // these two work in the background: follow them with update_status()
void update_install();       // the version last found
UpdateStatus update_status();
bool update_installing();    // installing, or about to restart
bool update_on_trial();      // new firmware, not yet found good: keep Wi-Fi on
