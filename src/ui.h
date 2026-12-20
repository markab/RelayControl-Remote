#pragma once
#include "doors.h"
#include "net.h"
#include "power.h"

void ui_init();
void ui_update(const BatteryInfo &b, const NetStatus &n);   // call often: redraws only what changed
void ui_show_last_door();                  // back to the door page used last
void ui_show_settings();                   // can't be reached by swiping from the doors
bool ui_in_settings();
void ui_show_hold_to_off(uint32_t heldMs, uint32_t totalMs);  // PWR held: a filling ring
void ui_hide_hold_to_off();
void ui_play_shutdown();                   // blocking, about 2.5 s
void ui_play_boot();                       // blocking, about 1 s
bool ui_take_reset();                      // once, after the factory reset button was held
void ui_play_notice(const char *text, uint32_t ms);   // blocking, over everything; stays up after
void ui_show_checking();                   // the status line says so until the doors have been asked
void ui_flash_message(const char *msg);    // brief toast
