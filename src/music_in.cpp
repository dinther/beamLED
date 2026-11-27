#include "music_in.h"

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

// A value the music set, inside the slider's Music limits
static float limited(int e, int j, float v) {
    float lo, hi;
    if (!musicLimit(e, j, lo, hi)) return v;
    if (!isnan(lo) && v < lo) v = lo;
    if (!isnan(hi) && v > hi) v = hi;
    return v;
}

float musicSource(int src, double beat) {
    switch (src) {
        case 0: return musicIntensity();
        case 1: return musicBuild();
        case 2: case 3: case 4: return musicDrum(src - 2);
        case 5: return (float)(beat - floor(beat));                 // through each beat
        case 6: { const double b = beat / 4; return (float)(b - floor(b)); }  // through each bar
        default: return 0.f;
    }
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
static void structure(int e, const EffectDef& def, float* pp, uint32_t animated, uint32_t linked, uint32_t& mask) {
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
        if (linked >> j & 1) continue;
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
        v = limited(e, j, constrain(v, d.min, d.max));
        if (d.step >= 1) v = roundf(v);
        pp[j] = v;
        drivenVal[j] = v;
        mask |= 1u << j;
    }
}

void musicDrive(int e, const EffectDef& def, float* pp, bool beatsTiming, uint32_t animated, uint32_t linked) {
    const float x = (musicIntensity() - 0.5f) * musicSettings.depth;  // -0.5 (quietest) .. 0.5 (fullest)
    const float b = musicBuild();  // 0..1 rising into the drop
    drivenEffect = e;
    uint32_t mask = 0;
    structure(e, def, pp, animated, linked, mask);
    if (fabsf(x) < 1e-4f && b <= 0) {
        drivenMask = mask;
        return;
    }
    for (int j = 0; j < def.n; j++) {
        const ParamDef& d = def.params[j];
        const float span = d.max - d.min;
        if (linked >> j & 1) continue;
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
        pp[j] = limited(e, j, pp[j]);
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
