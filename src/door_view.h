#pragma once
#include <stdint.h>
#include "rc_client.h"

// What a door's page says and which buttons it offers, worked out from the last answer from
// its controller. No Arduino or LVGL, for the host tests.

enum DoorLink : uint8_t {
    LINK_NOT_SET_UP,    // no address or access code yet
    LINK_NO_WIFI,
    LINK_WAITING,       // no answer yet since start-up or waking
    LINK_OK,
    LINK_UNREACHABLE,
    LINK_KEY_REJECTED,
    LINK_UNSUPPORTED,
    LINK_ERROR,
};

struct DoorSnapshot {
    DoorLink link;
    bool known;          // status holds a real answer, perhaps an old one
    rc_status_t status;
    uint32_t ageMs;      // since that answer
};

enum DoorTone : uint8_t { TONE_GREY, TONE_NORMAL, TONE_PROBLEM };

struct DoorView {
    const char *title;   // "Closed", "Can't reach"
    char detail[64];     // "Obstruction", "Last seen: Open"; usually empty
    DoorTone tone;
    int position;        // percent open, for the picture; -1: not known
    bool canOpen, canClose, canStop;
};

// Older than this, an answer no longer says what the door is doing.
static const uint32_t DOOR_FRESH_MS = 12000;
// Stop stays on offer this long after losing touch with a moving door.
static const uint32_t DOOR_STOP_GRACE_MS = 30000;

DoorView door_view(const DoorSnapshot &s);

// The page that works both doors at once. Open and Close need a live answer from both and
// neither moving, so "both" always means both; each goes to the doors not already there.
struct BothView { bool canOpen, canClose, canStop; };
BothView both_view(const DoorView &a, const DoorView &b);
bool door_is_moving(const DoorSnapshot &s);   // and the answer is fresh
// Toast for a command's result; nullptr when it was accepted.
const char *door_result_text(rc_result_t r, const char *controllerError);
// The controller's name as the screen's font can draw it (ASCII): accents dropped, curly
// quotes straightened, anything else "?".
void door_plain_name(const char *utf8, char *out, size_t size);
