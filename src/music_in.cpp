#include "music_in.h"

#include <math.h>

#include "effects.h"
#include "store.h"

// ---------------------------------------------------------------- sliders

// What the last frame's sliders were moved to, for the page (written by the render loop)
static float drivenVal[MAXP];
static uint32_t drivenMask = 0;
static int drivenEffect = -1;

uint32_t musicDriven(int& effect, float* out) {
    effect = drivenEffect;
    memcpy(out, drivenVal, sizeof(drivenVal));
    return drivenMask;
}

// 0..1, the same for the same phrase, event and slider (every play, every box)
static float seeded(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t h = a * 2654435761u ^ b * 40503u ^ c * 2246822519u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    return (h & 0xFFFF) / 65535.f;
}

// Structural sliders: cuts on the bar line (the section and the event count change only there)
static void structure(int e, const EffectDef& def, float* pp, uint32_t animated, uint32_t& mask) {
    if (!musicAnalysed() || musicSettings.depth <= 0) return;
    const uint8_t* bl = musicBlock();
    const uint8_t sec = bl[10] & 7, seed = bl[5], events = bl[14];
    const float g = fminf(1.f, musicSettings.depth);
    // Per section: size factor, count step, colour shift (share of the range)
    static const float SIZE[5] = {1.f, 1.4f, 1.15f, 0.85f, 0.7f};
    static const int COUNT[5] = {0, -1, 0, 0, 1};
    static const float COLOUR[5] = {0.f, -0.2f, -0.1f, 0.1f, 0.2f};
    const int s = sec <= 4 ? sec : 0;
    static const float TURNS[6] = {45, 90, 180, -45, -90, -135};
    for (int j = 0; j < def.n; j++) {
        const ParamDef& d = def.params[j];
        const float span = d.max - d.min;
        float v = pp[j];
        switch (effectsParamRole(e, j)) {
            case ROLE_SIZE:  // and a little seeded variety per section and phrase
                v *= 1.f + (SIZE[s] - 1.f) * g;
                v *= 1.f + (seeded(seed, sec, j) - 0.5f) * 0.3f * g;
                break;
            case ROLE_COUNT:
                if (!COUNT[s]) continue;
                v += COUNT[s];
                break;
            case ROLE_COLOUR:
                if (!COLOUR[s]) continue;
                v += COLOUR[s] * span * g;
                break;
            case ROLE_DIRECTION:  // each event turns it
                if (!events) continue;
                v += TURNS[(int)(seeded(seed, events, j) * 5.999f)] * g;
                while (v > d.max) v -= 360;
                while (v < d.min) v += 360;
                break;
            case ROLE_POSITION:  // each event a new spot, in the middle 60% of the range
                if (!events || (animated >> j & 1)) continue;
                v += ((d.min + span * (0.2f + 0.6f * seeded(seed, events, j + 16))) - v) * g;
                break;
            default: continue;
        }
        v = constrain(v, d.min, d.max);
        if (d.step >= 1) v = roundf(v);
        pp[j] = v;
        drivenVal[j] = v;
        mask |= 1u << j;
    }
}

void musicDrive(int e, const EffectDef& def, float* pp, bool beatsTiming, uint32_t animated) {
    const float x = (musicIntensity() - 0.5f) * musicSettings.depth;  // -0.5 (quietest) .. 0.5 (fullest)
    const float b = musicBuild();  // 0..1 rising into the drop
    drivenEffect = e;
    uint32_t mask = 0;
    structure(e, def, pp, animated, mask);
    if (fabsf(x) < 1e-4f && b <= 0) {
        drivenMask = mask;
        return;
    }
    for (int j = 0; j < def.n; j++) {
        const ParamDef& d = def.params[j];
        const float span = d.max - d.min;
        const ParamRole role = effectsParamRole(e, j);
        float v = pp[j];
        switch (role) {
            case ROLE_SPEED:  // a quarter as fast in the quietest bars, four times in the fullest
                if (beatsTiming && j == def.speedParam) continue;
                v *= exp2f(4.f * x + 2.f * b);
                break;
            case ROLE_CONTRAST: v += x * span + b * span * 0.3f; break;  // harder gaps when full
            case ROLE_SOFTNESS: v -= x * span + b * span * 0.3f; break;  // crisper when full, hazy when quiet
            case ROLE_BACKGROUND: v -= x * span * 0.6f; break;           // a glow when quiet, black when full
            default: continue;
        }
        // Speed may go past the slider's own range (up to 4 times its ends): the music needs more
        // room than a hand-set slider; the rest stay inside their sliders
        if (role == ROLE_SPEED)
            pp[j] = constrain(v, d.min < 0 ? d.min * 4 : d.min, d.max > 0 ? d.max * 4 : d.max);
        else
            pp[j] = constrain(v, d.min, d.max);
        drivenVal[j] = pp[j];
        mask |= 1u << j;
    }
    drivenMask = mask;
}

// ---------------------------------------------------------------- the look

static uint32_t lastKey = 0;
static int pickedFrom = -1;
int musicPickedFrom() { return pickedFrom; }

int musicPick(int current) {
    const uint32_t key = musicLookKey();
    if (!key) {
        lastKey = 0;
        return -1;
    }
    if (key == lastKey) return -1;  // a new pick only on a new character or a new phrase
    lastKey = key;
    const uint8_t c = musicCharacter();
    // The presets (In Auto) with that character; none: the nearest character that has some
    static const uint8_t NEAR[][3] = {
        {MUSIC_CHAR_CALM, MUSIC_CHAR_FLOWING, MUSIC_CHAR_BEAT},
        {MUSIC_CHAR_FLOWING, MUSIC_CHAR_CALM, MUSIC_CHAR_BEAT},
        {MUSIC_CHAR_BEAT, MUSIC_CHAR_FLOWING, MUSIC_CHAR_BUILD},
        {MUSIC_CHAR_BUILD, MUSIC_CHAR_BEAT, MUSIC_CHAR_FLOWING},
    };
    int cand[MAX_PRESETS], n = 0;
    for (const auto& row : NEAR) {
        if (row[0] != c) continue;
        for (uint8_t want : row) {
            for (int i = 0; i < presetCount; i++)
                if (presetInAuto(i) && (effectsCharacter(presets[i].effect) & want)) cand[n++] = i;
            if (n) break;
        }
    }
    pickedFrom = n;
    if (!n) return -1;
    // A new phrase gets another preset when there is one
    int k = musicChoose(n);
    if (cand[k] == current && n > 1) k = (k + 1) % n;
    return cand[k] != current ? cand[k] : -1;
}

// ---------------------------------------------------------------- the drop's flash

void musicFlashLeds(CRGB* leds, int n) {
    const float f = musicFlash();
    if (f <= 0) return;
    const uint8_t a = (uint8_t)(f * 255);
    for (int i = 0; i < n; i++) leds[i] = blend(leds[i], CRGB::White, a);
}
