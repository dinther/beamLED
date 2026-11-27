// Effects are evaluated at the real LED positions in metres: x along a row, y across the rows.
// Detail across the rows is kept soft, and edges are widened by each row's footprint (half the gap
// to its neighbours) so they don't pop as they cross a row. Stripe patterns are attenuated by the
// same footprint (area averaging).
#pragma once
#include "music_block.h"  // the characters
#include <FastLED.h>
#include "layout.h"

constexpr int MAXP = 8;

struct ParamDef {
    const char* name;
    float min, max, def, step;
    const char* help;  // what it does, for the page's tooltip and OSCQuery's description
    // 1: a length (%) or speed (%/s) as a share of the layout's shorter side; turned into the
    // effects' units (effectsToUnits: 1 = that side) before the effect gets it. 0: as it is.
    uint8_t rel;
};

struct Ctx {
    const float* p;       // parameters, see the effect's ParamDef list
    float dt;             // seconds since the last frame
    float* s;             // per-effect state (MAXP floats), zeroed when the preset changes
    const CRGB* lutWrap;  // palette as a loop
    const CRGB* lutLin;   // palette as a ramp, first colour -> last colour
    CRGB* out;            // [row * nx + led]
    // Beat sync (Ableton Link). dt is already scaled by the tempo when the preset follows it.
    double beat;          // beats since the session origin (bar = 4 beats)
    float bpm;
    float cycleBeats;     // > 0: timing in beats, the effect's cycle takes this many beats
    bool reverse;         // timing in beats: run the cycle backwards
    // The preset's step pattern (effects with steps): 4 lanes of 32 steps, bit s = step s flashes
    const uint32_t* steps = nullptr;
    float level = 1;  // Effect brightness 0..1, for effects that apply it themselves (ownLevel)
};

struct EffectDef {
    const char* name;
    uint8_t n;
    ParamDef params[MAXP];
    void (*render)(Ctx&);
    bool ownSparkle;      // the effect is sparkle itself; no overlay on top
    // Timing in beats: what one cycle is ("band", "revolution", ...) and which parameter it
    // replaces (the speed). nullptr / -1: the effect has no cycle, time timing only.
    const char* cycle;
    int8_t speedParam;
    const char* help;  // what the effect looks like
    bool steps = false;  // plays the preset's step pattern (a drum machine: Strobe)
    // Applies Effect brightness itself (c.level) instead of having all its output scaled: Strobe's
    // flashes stay at full power (under the master Brightness), only its background follows it
    bool ownLevel = false;
};

extern const EffectDef EFFECTS[];
extern const int NUM_EFFECTS;
// What a slider does for the music (the director's block, see music_in.h): speed, size, count,
// contrast (more = harder: Dark gaps), softness (more = softer), background, direction, position,
// colour; NONE: left as the preset has it. Speed, contrast, softness and background follow the
// music's intensity; the others are for changes on the bar line (later).
enum ParamRole : uint8_t { ROLE_NONE, ROLE_SPEED, ROLE_SIZE, ROLE_COUNT, ROLE_CONTRAST, ROLE_SOFTNESS,
                           ROLE_BACKGROUND, ROLE_DIRECTION, ROLE_POSITION, ROLE_COLOUR };
ParamRole effectsParamRole(int e, int j);
const char* effectsRoles(int e);
// What kind of look an effect gives, for the music's choice: calm (breakdowns, vocals without
// kick), flowing (bass breaks, grooves with vocals), beat (grooves, full sections), build (into a
// drop), hit (one bar on a drop or stop). Bits; an effect may have more than one.
enum : uint8_t { CHAR_CALM = MUSIC_CHAR_CALM, CHAR_FLOWING = MUSIC_CHAR_FLOWING, CHAR_BEAT = MUSIC_CHAR_BEAT,
                 CHAR_BUILD = MUSIC_CHAR_BUILD, CHAR_HIT = MUSIC_CHAR_HIT };
uint8_t effectsCharacter(int e);  // one letter per slider (s z n c k b d p o, . = none)
// Presets and backups saved before 2026-11-19 hold an effect's sliders in its old order: these
// move them to the order of EFFECTS (and back), or one old slider number to its number now
void effectsParamsFromOldOrder(int e, float* p);
void effectsParamsToOldOrder(int e, float* p);
int effectsParamFromOldOrder(int e, int old);
// The relative sliders' % (of the shorter side) to the effects' units (1 = the shorter side), in place
void effectsToUnits(const EffectDef& e, float* p);
// Presets saved before 2026-11-19 hold lengths and speeds in metres: to % of a 5 m shorter side
// (the layout they were made for), in place; and one value of slider j
void effectsMetresToPercent(int e, float* p);
// Presets saved before slider version 4 hold Centre X along the bars and Centre Y across: swapped,
// in place; and a motion's slider number (j) to its number now
void effectsSwapCentres(int e, float* p);
int effectsSwapCentreParam(int e, int j);
float effectsMetresToPercent(int e, int j, float v);

// (Re)compute LED positions from the layout; call after a layout change
void effectsInit();
// Renders effect e into c.out. mirror: only the left half (the middle LED too, for an odd count)
// is rendered, and the right half is its mirror image.
void effectsRender(const EffectDef& e, Ctx& c, bool mirror);
// ms per frame for effect e at its defaults (scratch buffer; the effect playing isn't disturbed)
float effectsBenchmark(int e, const CRGB* lutWrap, const CRGB* lutLin, int frames, bool mirror = false);
// Twinkles added on top of any effect. density 0..1. lut: their colours (a palette as a loop,
// each twinkle a random place on it); nullptr = white.
// div > 0: on the beat grid, div ticks per beat (0.25 = once every 4 beats ... 8 = every 1/8 beat): new twinkles
// start only on a tick (as many as would have started freely since the last one), or with burst
// a batch flashes on each tick and fades out before the next. beat: beats since the origin.
// colourStep: 0 = each twinkle a random colour from lut; above 0 each new twinkle that much
// further along the palette than the one before (0.5 = opposite colours in turn)
// ramp: each twinkle runs through this palette (as a ramp, first colour to last) over its life
// instead of taking one colour from lut: it covers what is under it at once, holds, and fades
// back over the last 30% of its life
void sparkleOverlay(CRGB* out, float density, float dt, const CRGB* lut = nullptr, double beat = 0,
                    float bpm = 120, float div = 0, bool burst = false, float colourStep = 0,
                    const CRGB* ramp = nullptr, float life = 1.2f,  // life: s, without bursts
                    uint8_t level = 255);                           // how strongly twinkles show
