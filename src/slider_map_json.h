// SHARED: the same, byte for byte, in every box's firmware. A slider map (slider_map.h) as JSON, for the
// page's API and the settings file: source (255 off, 254 Auto), auto (the source Auto uses), steps, lo, hi
// (0..255), from and to (the target range: its own when set, else the role's about v), set.
#pragma once
#include <ArduinoJson.h>

#include "music_block.h"
#include "slider_map.h"

inline void sliderMapJson(JsonObject x, const SliderMap& sm, uint8_t role, float v, float mn, float mx) {
    float f, t;
    sliderMapRange(sm, role, v, mn, mx, f, t);
    x["source"] = sm.source;
    x["auto"] = sliderMapSource(sliderMapDefault(), role);
    x["steps"] = sliderMapSteps(sm, role);
    x["lo"] = sm.lo;
    x["hi"] = sm.hi;
    x["from"] = f;
    x["to"] = t;
    x["set"] = (sm.steps & SM_RANGE_SET) != 0;
}

// An edit from the page: only the fields given (from and to together set the range; reset: the role's)
inline void sliderMapEdit(SliderMap& sm, JsonVariantConst in) {
    if (in["source"].is<int>()) {
        const int v = in["source"].as<int>();
        if (v == SM_AUTO || v == SM_OFF || (v >= 0 && v < MUSIC_SOURCES)) sm.source = (uint8_t)v;
    }
    if (in["steps"].is<int>()) sm.steps = (sm.steps & SM_RANGE_SET) | (in["steps"].as<int>() & (SM_STEPS | SM_IN_TURN));
    if (in["lo"].is<int>()) sm.lo = (uint8_t)constrain(in["lo"].as<int>(), 0, 255);
    if (in["hi"].is<int>()) sm.hi = (uint8_t)constrain(in["hi"].as<int>(), 0, 255);
    if (in["from"].is<float>() && in["to"].is<float>()) {
        sm.from = in["from"].as<float>();
        sm.to = in["to"].as<float>();
        sm.steps |= SM_RANGE_SET;
    }
    if (in["reset"] | false) sm.steps &= ~SM_RANGE_SET;
}

// From a settings file (missing: as `fallback`)
inline void sliderMapRestore(SliderMap& sm, JsonVariantConst x, const SliderMap& fallback) {
    sm = fallback;
    if (x.isNull()) return;
    const int src = x["source"] | (int)fallback.source;
    sm.source = (src == SM_AUTO || src == SM_OFF || (src >= 0 && src < MUSIC_SOURCES)) ? (uint8_t)src : fallback.source;
    sm.steps = (uint8_t)((x["steps"] | 0) & (SM_STEPS | SM_IN_TURN));
    sm.lo = (uint8_t)constrain(x["lo"] | 0, 0, 255);
    sm.hi = (uint8_t)constrain(x["hi"] | 255, 0, 255);
    if (x["set"] | false) sm.from = x["from"] | 0.f, sm.to = x["to"] | 0.f, sm.steps |= SM_RANGE_SET;
}

// Its recording for the page: [[signal 0..255 ...], [value 0..255 of the slider ...]], or null
inline void sliderTraceJson(JsonObject o, const char* key, const uint8_t* raw, const uint8_t* out, int n) {
    if (!n) return;
    JsonArray a = o[key].to<JsonArray>();  // (a variant of a missing key can't be written)
    JsonArray r = a.add<JsonArray>(), q = a.add<JsonArray>();
    for (int k = 0; k < n; k++) r.add(raw[k]), q.add(out[k]);
}
