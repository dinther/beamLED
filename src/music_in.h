// What beamLED does with the music block (music_block.h, shared with the other boxes): the
// sliders the music moves, the preset it picks, the drop's flash on the LEDs.
#pragma once
#include <Arduino.h>
#include <FastLED.h>  // CRGB

#include "music_block.h"

struct EffectDef;
// Once a frame, before rendering: the sliders of effect `e` in pp (after the preset's Animations)
// moved by the playing preset's slider maps (slider_map.h), times Follow the music. animated: sliders
// with an Animation (bit j), linked: those an Animation moves by the music: left alone (yours).
// beatsTiming: the speed slider is the beat's
void musicDrive(int e, const EffectDef& def, float* pp, bool beatsTiming, uint32_t animated, uint32_t linked, double beat);
uint8_t musicSliderRole(int e, int j);  // the slider's role as the maps know it (SM_ROLE_*)
uint32_t musicDrivenSignals(float* out);  // each moved slider's signal now (MAXP values), for the page
int musicMapTrace(int j, uint8_t* raw, uint8_t* out);  // slider j's map, since last asked (SignalTrace)
float musicBrightness(float v, double beat);  // the brightness (0..255) under Music in's map
int musicLevelTrace(uint8_t* raw, uint8_t* out);  // its recording, since last asked
void musicLimitsForget();  // removes the old Music limits' key (once)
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
