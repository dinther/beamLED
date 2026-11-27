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

static uint8_t byte01(float x) { return (uint8_t)(x <= 0 ? 0 : x >= 1 ? 255 : x * 255 + 0.5f); }

void SignalTrace::add(float raw01, float out01, uint32_t nowMs) {
    if (n && nowMs - last < (uint32_t)STEP_MS) return;
    last = n ? last + STEP_MS : nowMs;  // on a steady 20 a second
    if (nowMs - last > (uint32_t)STEP_MS) last = nowMs;
    if (n == MAX) {  // full (nobody fetched): drop the oldest
        for (int k = 1; k < MAX; k++) raw[k - 1] = raw[k], out[k - 1] = out[k];
        n--;
    }
    raw[n] = byte01(raw01);
    out[n] = byte01(out01);
    n++;
}

int SignalTrace::take(uint8_t* rawTo, uint8_t* outTo) {
    const int k = n;
    for (int i = 0; i < k; i++) rawTo[i] = raw[i], outTo[i] = out[i];
    n = 0;
    return k;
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
