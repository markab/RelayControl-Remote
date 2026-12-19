#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// The name shown at start-up, as in "Colin's Door Remote".
#define REMOTE_NAME_MAX 20

// What was typed, as the remote's fonts can show it: plain letters only. Phones type curly
// apostrophes, which become straight ones; accented letters lose the accent; anything else
// goes. out takes REMOTE_NAME_MAX + 1 bytes.
inline void remote_name_clean(const char *in, char *out) {
    static const char LATIN[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";   // U+00C0 to U+00FF
    size_t n = 0;
    while (*in && n < REMOTE_NAME_MAX) {
        uint8_t c = (uint8_t)*in++;
        char o = 0;
        if (c < 0x80) {
            o = c >= ' ' && c < 0x7F ? (char)c : ' ';
        } else if (c == 0xC3 && ((uint8_t)*in & 0xC0) == 0x80) {
            o = LATIN[(uint8_t)*in & 0x3F];
        } else if (c == 0xE2 && (uint8_t)in[0] == 0x80) {
            uint8_t d = (uint8_t)in[1];
            o = d == 0x98 || d == 0x99 ? '\'' : d == 0x9C || d == 0x9D ? '"' : d == 0x93 || d == 0x94 ? '-' : 0;
        }
        while (((uint8_t)*in & 0xC0) == 0x80) in++;   // the rest of this character
        if (!o || (o == ' ' && (n == 0 || out[n - 1] == ' '))) continue;
        out[n++] = o;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = '\0';
}
