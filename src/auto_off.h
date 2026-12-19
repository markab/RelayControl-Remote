#pragma once
#include <stdint.h>

// When to power off on battery: so many minutes since the remote was last used.
// Times are millis(), so differences survive it wrapping round.
struct AutoOff {
    uint32_t lastUse = 0;

    void used(uint32_t at) {
        if ((int32_t)(at - lastUse) > 0) lastUse = at;
    }
    bool due(uint32_t now, uint16_t mins) const { return mins && now - lastUse >= mins * 60000UL; }
};
