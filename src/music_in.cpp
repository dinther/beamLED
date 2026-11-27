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

void musicDrive(int e, const EffectDef& def, float* pp, bool beatsTiming) {
    const float x = (musicIntensity() - 0.5f) * musicSettings.depth;  // -0.5 (quietest) .. 0.5 (fullest)
    const float b = musicBuild();  // 0..1 rising into the drop
    drivenEffect = e;
    uint32_t mask = 0;
    if (fabsf(x) < 1e-4f && b <= 0) {
        drivenMask = 0;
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
