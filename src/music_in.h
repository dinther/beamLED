// What beamLED does with the music block (music_block.h, shared with the other boxes): the
// sliders the music moves, the preset it picks, the drop's flash on the LEDs.
#pragma once
#include <Arduino.h>
#include <FastLED.h>  // CRGB

#include "music_block.h"

// Once a frame, before rendering: speed, contrast, softness and background sliders of effect `e`
// in pp (after the preset's Animations) moved by the intensity and a build. beatsTiming: the
// effect's speed slider is replaced by the beat cycle and left alone. Speed x0.25 .. x4 (and up to
// x4 more in a build, past the slider's own range), contrast and softness +-50% of the range,
// background +-30%; times Follow the music (depth).
struct EffectDef;
// Structural sliders change as cuts on the bar line: size, count and colour with the section
// (smaller, more and wider at full; larger, fewer and narrower in a breakdown), direction and
// position on each event (a seeded turn, a seeded spot). animated: sliders with an Animation (bit j):
// their position is left alone, a direction still turns.
// linked: sliders an Animation moves by the music (bit j): left to it, not driven again.
// Every slider the music moves stays inside its Music limits (musicLimit), when set.
void musicDrive(int e, const EffectDef& def, float* pp, bool beatsTiming, uint32_t animated, uint32_t linked, double beat);
uint8_t musicSliderRole(int e, int j);  // the slider's role as the maps know it (SM_ROLE_*)
uint32_t musicDrivenSignals(float* out);
int musicMapTrace(int j, uint8_t* raw, uint8_t* out);
float musicBrightness(float v, double beat);  // the brightness (0..255) under Music in's map
int musicLevelTrace(uint8_t* raw, uint8_t* out);  // its recording, since last asked  // slider j's map, since last asked (SignalTrace)  // each moved slider's signal now (MAXP values), for the page
// Music limits: per effect and slider, the range the music may move it in (NAN = no limit).
// Saved under NVS key "mlim".
void musicLimitsLoad();
void musicLimitsSave();
bool musicLimit(int e, int j, float& lo, float& hi);  // false: none set
void musicSetLimit(int e, int j, float lo, float hi);  // NAN for either end = none
// The music sources for Animations: musicSource() in music_block.h (shared)
// For the page: the sliders the last frame moved (bit j = slider j) and their values, in the
// sliders' units; effect: which effect they belong to
uint32_t musicDriven(int& effect, float* out);  // out: MAXP values
// Once a frame: the preset the music wants now (a cut on the bar line), or -1 to leave it: on a new
// character or phrase, an In Auto preset whose effect has the character the section asks for
int musicPick(int current);
int musicPickedFrom();               // how many presets the last pick had to choose from
void musicFlashLeds(CRGB* leds, int n);  // a drop's white flash on top of the rendered frame
// The Sparkle overlay while the director chooses the looks (musicPicking): how much (0..1) and how
// long a twinkle lasts (s). Gentle in breakdowns, more in full sections, rising through a build, a
// burst on a drop, a spray on each hat. Twinkles in the playing palette (the director's scheme).
void musicSparkle(float& amount, float& life);
