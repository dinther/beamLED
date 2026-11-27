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
void musicDrive(int e, const EffectDef& def, float* pp, bool beatsTiming, uint32_t animated);
// For the page: the sliders the last frame moved (bit j = slider j) and their values, in the
// sliders' units; effect: which effect they belong to
uint32_t musicDriven(int& effect, float* out);  // out: MAXP values
// Once a frame: the preset the music wants now (a cut on the bar line), or -1 to leave it: on a new
// character or phrase, an In Auto preset whose effect has the character the section asks for
int musicPick(int current);
int musicPickedFrom();               // how many presets the last pick had to choose from
void musicFlashLeds(CRGB* leds, int n);  // a drop's white flash on top of the rendered frame
