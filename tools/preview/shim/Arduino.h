// Just enough of Arduino to compile src/ui.cpp on a computer.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <string>

using std::max;
using std::min;
#define constrain(x, lo, hi) ((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))
#define FW_VERSION "0.1.0"

class String {
    std::string s;

public:
    String(const char *c = "") : s(c) {}
    String(const std::string &c) : s(c) {}
    String(int v) : s(std::to_string(v)) {}
    String(float v, int places) { char b[32]; snprintf(b, sizeof(b), "%.*f", places, v); s = b; }
    const char *c_str() const { return s.c_str(); }
    unsigned length() const { return (unsigned)s.size(); }
    bool isEmpty() const { return s.empty(); }
    String &operator+=(const String &o) { s += o.s; return *this; }
    friend String operator+(const String &a, const String &b) { return String(a.s + b.s); }
    bool operator==(const String &o) const { return s == o.s; }
    bool operator!=(const String &o) const { return s != o.s; }
};

uint32_t millis();
void delay(uint32_t ms);

#define MALLOC_CAP_INTERNAL 1
inline size_t heap_caps_get_total_size(int) { return 320 * 1024; }
inline size_t heap_caps_get_free_size(int) { return 190 * 1024; }
struct EspShim {
    size_t getPsramSize() { return 8 << 20; }
    size_t getFreePsram() { return 7 << 20; }
};
extern EspShim ESP;
