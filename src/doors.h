#pragma once
#include <Arduino.h>
#include "door_view.h"

// The two controllers. Each has its own task, which is the only user of its rc_client, so
// requests to one controller are never in flight together and one that can't be reached
// doesn't hold up the other.

static const int DOOR_COUNT = 2;

struct DoorInfo {
    DoorSnapshot snap;
    char name[RC_NAME_MAX + 1];   // the controller's name once known, else "Door 1"
    bool busy;                    // a command is waiting or being sent
    uint32_t checkSeq;    // goes up each time the controller has been asked, whatever the answer
    uint32_t resultSeq;           // goes up when a command finishes
    rc_result_t result;
    char error[96];
};

void doors_begin();                        // load settings and start the tasks
DoorInfo doors_get(int i);                 // thread-safe copy
void doors_command(int i, rc_door_cmd_t cmd);   // replaces one not sent yet; dropped if not sent within 3 s
void doors_refresh();                      // ask both now
enum DoorsPace : uint8_t { PACE_ACTIVE, PACE_DIMMED, PACE_OFF };
void doors_set_pace(DoorsPace pace);       // PACE_OFF also forgets that the last answers were live

String doors_address(int i);               // "192.168.1.50" or "host:8081"; empty if not set
// From the setup page. Empty address or code: keep what's saved; address "none": remove the
// door. Returns "" or what was wrong, in which case nothing changed for that door.
String doors_configure(int i, const String &address, const String &code);
