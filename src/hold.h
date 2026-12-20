#pragma once
#include <stdint.h>

// Press and hold, judged only from touch readings that found the finger still down. If the
// loop stalls (Wi-Fi, flash), the gap counts for at most one normal reading, so a finger
// lifted during a stall can never complete a hold. No Arduino or LVGL, for the host tests.
struct Hold {
    static const uint32_t NEED_MS = 1000;
    static const uint32_t MAX_STEP_MS = 60;

    uint32_t need = NEED_MS;
    uint32_t held = 0;
    uint32_t last = 0;
    bool active = false;

    void press(uint32_t now) {
        held = 0;
        last = now;
        active = true;
    }
    void cancel() { active = false; held = 0; }
    // The finger is down now. True once, when it has been held long enough.
    bool still_down(uint32_t now) {
        if (!active) return false;
        uint32_t step = now - last;
        last = now;
        held += step > MAX_STEP_MS ? MAX_STEP_MS : step;
        if (held < need) return false;
        active = false;
        return true;
    }
    int percent() const { return active ? (int)(held * 100 / need) : 0; }
};
