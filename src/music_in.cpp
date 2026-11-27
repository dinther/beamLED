#include "music_in.h"
#include "signal_map.h"
#include "slider_map.h"

#include <Preferences.h>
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

// ---------------------------------------------------------------- limits and sources

static float* limLo = nullptr;  // [NUM_EFFECTS * MAXP], from the heap; NAN = none
static float* limHi = nullptr;

static bool limitsReady() {
    if (limLo) return true;
    const size_t n = (size_t)NUM_EFFECTS * MAXP;
    limLo = (float*)malloc(n * sizeof(float));
    limHi = (float*)malloc(n * sizeof(float));
    if (!limLo || !limHi) {
        free(limLo);
        free(limHi);
        limLo = limHi = nullptr;
        return false;
    }
    for (size_t k = 0; k < n; k++) limLo[k] = limHi[k] = NAN;
    return true;
}

// Saved as (effect, slider, lo, hi) records, so adding effects or sliders never breaks a save
struct LimitRec {
    uint8_t e, j, pad[2];
    float lo, hi;
};

void musicLimitsLoad() {
    if (!limitsReady()) return;
    Preferences p;
    p.begin("beamled", true);
    const size_t len = p.isKey("mlim") ? p.getBytesLength("mlim") : 0;
    if (len && len % sizeof(LimitRec) == 0 && len <= 256 * sizeof(LimitRec)) {
        LimitRec* r = (LimitRec*)malloc(len);
        if (r) {
            p.getBytes("mlim", r, len);
            for (size_t k = 0; k < len / sizeof(LimitRec); k++)
                if (r[k].e < NUM_EFFECTS && r[k].j < EFFECTS[r[k].e].n) {
                    limLo[r[k].e * MAXP + r[k].j] = r[k].lo;
                    limHi[r[k].e * MAXP + r[k].j] = r[k].hi;
                }
            free(r);
        }
    }
    p.end();
}

void musicLimitsSave() {
    if (!limitsReady()) return;
    LimitRec r[256];
    int n = 0;
    for (int e = 0; e < NUM_EFFECTS; e++)
        for (int j = 0; j < EFFECTS[e].n && n < 256; j++) {
            const float lo = limLo[e * MAXP + j], hi = limHi[e * MAXP + j];
            if (isnan(lo) && isnan(hi)) continue;
            r[n++] = {(uint8_t)e, (uint8_t)j, {0, 0}, lo, hi};
        }
    Preferences p;
    p.begin("beamled", false);
    if (n) p.putBytes("mlim", r, n * sizeof(LimitRec));
    else if (p.isKey("mlim")) p.remove("mlim");
    p.end();
}

bool musicLimit(int e, int j, float& lo, float& hi) {
    if (!limLo || e < 0 || e >= NUM_EFFECTS || j < 0 || j >= MAXP) return false;
    lo = limLo[e * MAXP + j];
    hi = limHi[e * MAXP + j];
    return !isnan(lo) || !isnan(hi);
}

void musicSetLimit(int e, int j, float lo, float hi) {
    if (!limitsReady() || e < 0 || e >= NUM_EFFECTS || j < 0 || j >= EFFECTS[e].n) return;
    if (!isnan(lo) && !isnan(hi) && lo > hi) std::swap(lo, hi);
    limLo[e * MAXP + j] = lo;
    limHi[e * MAXP + j] = hi;
}



// The slider maps (slider_map.h): each slider of the playing preset moved by its map, unless an
// Animation moves it (yours) or Beats timing gives its speed to the beat. drivenSig: each map's
// signal now, for the page
static float drivenSig[MAXP];
static SignalTrace mapTrace[MAXP];  // 20 a second, for the page

int musicMapTrace(int j, uint8_t* raw, uint8_t* out) { return j >= 0 && j < MAXP ? mapTrace[j].take(raw, out) : 0; }

// The brightness under Music in's map (0..255), recorded for the page
static SignalTrace levelTrace;
float musicBrightness(float v, double beat) {
    float out, sig;
    if (!sliderMapApply(musicSettings.level, SM_ROLE_LEVEL, v, 0, 255, false, 1, beat, out, sig)) return v;
    levelTrace.add(sig, out / 255.f, millis());
    return out;
}
int musicLevelTrace(uint8_t* raw, uint8_t* out) { return levelTrace.take(raw, out); }

static uint8_t smRole(ParamRole r) {
    switch (r) {
        case ROLE_SPEED: return SM_ROLE_SPEED;
        case ROLE_CONTRAST: return SM_ROLE_CONTRAST;
        case ROLE_SOFTNESS: return SM_ROLE_SOFTNESS;
        case ROLE_BACKGROUND: return SM_ROLE_BACKGROUND;
        case ROLE_SIZE: return SM_ROLE_SIZE;
        case ROLE_COUNT: return SM_ROLE_COUNT;
        case ROLE_COLOUR: return SM_ROLE_COLOUR;
        case ROLE_DIRECTION: return SM_ROLE_DIRECTION;
        case ROLE_POSITION: return SM_ROLE_POSITION;
        default: return SM_ROLE_NONE;
    }
}
uint8_t musicSliderRole(int e, int j) { return smRole(effectsParamRole(e, j)); }

uint32_t musicDrivenSignals(float* out) {
    memcpy(out, drivenSig, sizeof(drivenSig));
    return drivenMask;
}

void musicDrive(int e, const EffectDef& def, float* pp, bool beatsTiming, uint32_t animated, uint32_t linked, double beat) {
    drivenEffect = e;
    uint32_t mask = 0;
    const int i = settings.current;
    const float follow = musicSettings.depth * presetFollow(i);  // the master times the preset's own
    if (presetMaps && i >= 0 && i < presetCount && follow > 0)
        for (int j = 0; j < def.n; j++) {
            if ((linked | animated) >> j & 1) continue;  // an animated slider is yours
            if (beatsTiming && j == def.speedParam) continue;  // its speed is the beat's
            const ParamDef& d = def.params[j];
            float v, sig;
            if (!sliderMapApply(presetMaps[i].m[j], musicSliderRole(e, j), pp[j], d.min, d.max, d.step >= 1, follow, beat, v, sig))
                continue;
            pp[j] = v;
            drivenVal[j] = v;
            drivenSig[j] = sig;
            mapTrace[j].add(sig, d.max > d.min ? (v - d.min) / (d.max - d.min) : 0, millis());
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
                if (presetInAuto(i) && (presetCharacter(i) & want)) cand[n++] = i;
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

// ---------------------------------------------------------------- sparkle

void musicSparkle(float& amount, float& life) {
    static const float BASE[5] = {0.f, 0.15f, 0.05f, 0.f, 0.1f};  // none, breakdown, bass break, groove, full
    static const float LIFE[5] = {1.2f, 2.5f, 1.5f, 0.8f, 0.6f};
    const uint8_t sec = musicBlock()[10] & 7;
    const int s = sec <= 4 ? sec : 0;
    const float g = fminf(1.f, musicSettings.depth);
    float a = BASE[s];
    a += 0.5f * musicBuild();                 // rising into the drop
    a += 0.35f * musicDrum(2);                // a spray on each hat
    if (musicFlash() > 0) a = fmaxf(a, 0.9f * musicFlash());  // the drop's burst
    // Only where the director lets the LEDs play
    a *= musicRoleLevel(MUSIC_GROUP_LED) > 0 ? 1.f : 0.f;
    amount = fminf(1.f, a * g);
    life = musicBuild() > 0 || musicFlash() > 0 ? 0.5f : LIFE[s];
}

// ---------------------------------------------------------------- the drop's flash

void musicFlashLeds(CRGB* leds, int n) {
    const float f = musicFlash();
    if (f <= 0) return;
    const uint8_t a = (uint8_t)(f * 255);
    for (int i = 0; i < n; i++) leds[i] = blend(leds[i], CRGB::White, a);
}
