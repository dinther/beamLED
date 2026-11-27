// Signal map: one signal (0..1) onto a target, as MadMapper maps a source to a parameter.
//
// SHARED: this file and signal_map.cpp are the same, byte for byte, in every box's firmware.
//
//   source range  lo .. hi of the signal that counts (below lo: the start of the target, above hi: its end)
//   filter        0 off, 1 smooth (~0.15 s), 2 slow (~0.8 s), 3 peak hold (up at once, down over ~0.5 s)
//   curve         -16..15: 0 straight; above, slow at first and fast near the top; below, the other way
//   toggle        the result jumps to 0 or 1 at the middle of the source range
// The result is 0..1, the place between the target's two ends (the caller has them). Filter, curve
// and toggle pack into one byte (signalMapPack) for storage.
#pragma once
#include <stdint.h>

uint8_t signalMapPack(bool toggle, int filter, int curve);
bool signalMapToggle(uint8_t opts);
int signalMapFilter(uint8_t opts);
int signalMapCurve(uint8_t opts);

// A map's memory (its filter); one per mapped signal, kept by the caller
struct SignalMapState {
    float held = 0;
};
float signalMap(SignalMapState& st, float raw, uint8_t opts, float lo, float hi, float dt);

// A recording of a mapped signal for a page to play back: the signal and the result (0..255), 20 a
// second, up to 32 (1.6 s); the page fetches them (take) once a second and plays them back, a second
// behind, so it shows how lively the signal is
struct SignalTrace {
    static constexpr int MAX = 32, STEP_MS = 50;
    uint8_t raw[MAX], out[MAX];
    uint8_t n = 0;
    uint32_t last = 0;
    void add(float raw01, float out01, uint32_t nowMs);
    int take(uint8_t* rawTo, uint8_t* outTo);  // copies them (MAX each) and empties; how many
};
