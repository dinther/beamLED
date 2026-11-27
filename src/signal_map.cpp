// SHARED: the same, byte for byte, in every box's firmware. See signal_map.h.
#include "signal_map.h"

#include <math.h>

uint8_t signalMapPack(bool toggle, int filter, int curve) {
    filter = filter < 0 ? 0 : filter > 3 ? 3 : filter;
    curve = curve < -16 ? -16 : curve > 15 ? 15 : curve;
    return (uint8_t)((toggle ? 1 : 0) | filter << 1 | (curve & 31) << 3);
}
bool signalMapToggle(uint8_t o) { return o & 1; }
int signalMapFilter(uint8_t o) { return o >> 1 & 3; }
int signalMapCurve(uint8_t o) {
    const int c = o >> 3 & 31;
    return c < 16 ? c : c - 32;
}

float signalMap(SignalMapState& st, float raw, uint8_t opts, float lo, float hi, float dt) {
    float x = raw;
    float& y = st.held;
    switch (signalMapFilter(opts)) {
        case 1: y += (x - y) * (1.f - expf(-dt / 0.15f)); x = y; break;
        case 2: y += (x - y) * (1.f - expf(-dt / 0.8f)); x = y; break;
        case 3: y = fmaxf(x, y * expf(-dt / 0.5f)); x = y; break;
        default: y = x; break;
    }
    float f = hi > lo + 1e-4f ? (x - lo) / (hi - lo) : (x >= lo ? 1.f : 0.f);
    f = f < 0 ? 0 : f > 1 ? 1 : f;
    const int c = signalMapCurve(opts);
    if (c) f = powf(f, exp2f(c / 4.f));
    if (signalMapToggle(opts)) f = f >= 0.5f ? 1.f : 0.f;
    return f;
}
