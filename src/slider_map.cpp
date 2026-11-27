// SHARED: the same, byte for byte, in every box's firmware. See slider_map.h.
#include "slider_map.h"

#include <math.h>

#include "music_block.h"

static constexpr uint8_t SRC_INTENSITY = 0, SRC_SECTION = 7, SRC_EVENT = 8, SRC_PLAYING = 28;  // (Playing and Avg volume: see musicSourceWithoutMusic)

SliderMap sliderMapDefault() { return SliderMap{SM_AUTO, 0, 0, 255, 0, 0}; }

uint8_t sliderMapSource(const SliderMap& m, uint8_t role) {
    if (m.source != SM_AUTO) return m.source < MUSIC_SOURCES ? m.source : SM_OFF;
    switch (role) {
        case SM_ROLE_SPEED: case SM_ROLE_PERIOD: case SM_ROLE_CONTRAST: case SM_ROLE_SOFTNESS: case SM_ROLE_BACKGROUND:
            return SRC_INTENSITY;
        case SM_ROLE_SIZE: case SM_ROLE_COUNT: case SM_ROLE_COLOUR: return SRC_SECTION;
        case SM_ROLE_DIRECTION: case SM_ROLE_POSITION: return SRC_EVENT;
        default: return SM_OFF;
    }
}

uint8_t sliderMapSteps(const SliderMap& m, uint8_t role) {
    if (m.source != SM_AUTO) return m.steps & (SM_STEPS | SM_IN_TURN);
    return role == SM_ROLE_DIRECTION ? 8 : 0;  // the rules: 45 degree turns; a new place anywhere
}

static float clampf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }

void sliderMapRange(const SliderMap& m, uint8_t role, float v, float mn, float mx, float& from, float& to) {
    if (m.steps & SM_RANGE_SET) {
        from = m.from;
        to = m.to;
        return;
    }
    const float span = mx - mn;
    switch (role) {
        case SM_ROLE_SPEED:  // a quarter to four times (the middle of the signal: the preset's value)
            from = v / 4;
            to = v * 4;
            break;
        case SM_ROLE_PERIOD:  // four times as long when quiet, a quarter when full
            from = v * 4;
            to = v / 4;
            break;
        case SM_ROLE_CONTRAST: from = v - 0.5f * span; to = v + 0.5f * span; break;
        case SM_ROLE_SOFTNESS: from = v + 0.5f * span; to = v - 0.5f * span; break;      // crisper when full
        case SM_ROLE_BACKGROUND: from = v + 0.3f * span; to = v - 0.3f * span; break;    // a glow when quiet
        case SM_ROLE_SIZE: from = v * 1.4f; to = v * 0.7f; break;                         // smaller when full
        case SM_ROLE_COUNT: from = v - 1; to = v + 1; break;
        case SM_ROLE_COLOUR: from = v - 0.2f * span; to = v + 0.2f * span; break;
        case SM_ROLE_DIRECTION: from = mn; to = mx; break;
        case SM_ROLE_POSITION: from = mn + 0.2f * span; to = mn + 0.8f * span; break;
        case SM_ROLE_LEVEL: from = mn; to = v; break;  // dark up to the set brightness (Playing: dark without music)
        default: from = mn; to = mx; break;  // no rule: the whole slider
    }
    if (role != SM_ROLE_SPEED && role != SM_ROLE_PERIOD) {
        from = clampf(from, mn, mx);
        to = clampf(to, mn, mx);
    }
}

bool sliderMapApply(const SliderMap& m, uint8_t role, float v, float mn, float mx, bool integer, float follow,
                    double beat, float& out, float& signal) {
    const uint8_t src = sliderMapSource(m, role);
    if (src == SM_OFF || (!musicFresh() && !(musicSourceWithoutMusic(src) && musicSettings.enabled))) return false;  // they say there is none
    const float raw = musicSource(src, beat);
    signal = raw;
    const float lo = m.lo / 255.f, hi = m.hi / 255.f;
    // lo past hi: the signal the other way round; the same: a threshold
    float f = fabsf(hi - lo) > 1e-4f ? (raw - lo) / (hi - lo) : (raw >= lo ? 1.f : 0.f);
    f = clampf(f, 0, 1);
    const bool wrap = role == SM_ROLE_DIRECTION;
    if (src == SRC_EVENT) {  // jumps: that many places across the range, at random or in turn
        const uint8_t st = sliderMapSteps(m, role);
        const int n = st & SM_STEPS;
        if (n >= 2) {
            const int k = st & SM_IN_TURN ? musicBlock()[14] % n : (int)(f * n * 0.9999f);
            f = wrap ? (float)k / n : (float)k / (n - 1);
        }
    }
    float from, to;
    sliderMapRange(m, role, v, mn, mx, from, to);
    float x;
    const bool speedy = role == SM_ROLE_SPEED || role == SM_ROLE_PERIOD;
    const bool geometric = speedy && from * to > 0;  // speeds scale by factors (either way round)
    if (geometric) x = from * powf(to / from, f);
    else x = from + (to - from) * f;
    // Follow the music: how far from the preset's value it may go
    if (geometric && v * x > 0) x = v * powf(x / v, follow);
    else x = v + (x - v) * follow;
    if (speedy) x = clampf(x, mn < 0 ? mn * 4 : mn / 4, mx > 0 ? mx * 4 : mx / 4);  // past the slider, up to 4 times
    else if (wrap) {
        const float span = mx - mn;
        if (span > 0) x = mn + fmodf(fmodf(x - mn, span) + span, span);
    } else x = clampf(x, mn, mx);
    if (integer) x = roundf(x);
    out = x;
    return true;
}
