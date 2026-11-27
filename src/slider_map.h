// Slider maps: what the music does to each slider of a preset, one map per slider, saved with the preset.
//
// SHARED: this file and slider_map.cpp are the same, byte for byte, in every box's firmware.
//
// A map picks a music source (music_block.h: Volume, Intensity, Section, Event ...), takes the part of
// it between lo and hi (the source range), and moves the slider across its target range (from .. to,
// in the slider's units; they may cross). "Follow the music" scales that range about the preset's own
// value. A map left on Auto uses the slider's role (speed, size, position ...) for its source and its
// range, as the music's rules did before maps: speed with the intensity (a quarter to four times the
// preset's value), size, count and colour with the section, direction and position with each event.
// With Event, `steps` sets the jumps: 0 any value, 2..63 that many places across the range (a direction
// wraps round, so 8 steps over -180..180 are 45 degree turns), random or (SM_IN_TURN) one by one.
#pragma once
#include <stdint.h>

// The roles a box gives its sliders (each box maps its own role letters onto these)
enum : uint8_t { SM_ROLE_NONE, SM_ROLE_SPEED, SM_ROLE_CONTRAST, SM_ROLE_SOFTNESS, SM_ROLE_BACKGROUND, SM_ROLE_SIZE,
                 SM_ROLE_COUNT, SM_ROLE_COLOUR, SM_ROLE_DIRECTION, SM_ROLE_POSITION,
                 SM_ROLE_PERIOD,   // a period (beats or seconds per cycle): faster is smaller, as speed the other way
                 SM_ROLE_LEVEL };  // the box's brightness (Music in's map): dark up to the set value

constexpr uint8_t SM_OFF = 0xFF, SM_AUTO = 0xFE;  // source: none, or the role's own; else a music source
constexpr uint8_t SM_IN_TURN = 0x80, SM_RANGE_SET = 0x40, SM_STEPS = 0x3F;  // in `steps`

struct SliderMap {
    uint8_t source;  // SM_OFF, SM_AUTO or a music source (0 .. MUSIC_SOURCES-1)
    uint8_t steps;   // Event: SM_STEPS places (0 any), SM_IN_TURN; SM_RANGE_SET: from/to are set
    uint8_t lo, hi;  // the source range, 0..255 of the signal's 0..1 (lo above hi: inverted)
    float from, to;  // the target range in the slider's units (when SM_RANGE_SET; else the role's default)
};
static_assert(sizeof(SliderMap) == 12, "SliderMap is saved as is: its size must not change");

SliderMap sliderMapDefault();  // Auto, the whole signal, the default range
uint8_t sliderMapSource(const SliderMap& m, uint8_t role);  // the source that counts (SM_OFF: none)
uint8_t sliderMapSteps(const SliderMap& m, uint8_t role);   // Event's steps that count (with SM_IN_TURN)
// The target range: its own, else the role's default about the preset's value v (slider min..max)
void sliderMapRange(const SliderMap& m, uint8_t role, float v, float mn, float mx, float& from, float& to);
// The slider's value under the music. False: the map doesn't move it now (off, no fresh music).
// v: the preset's value (after its Animations); follow: how far (0..3); integer: a whole-number slider;
// speedMax: speeds may go past the slider's ends, up to 4 times them. signal: the source's 0..1 now.
bool sliderMapApply(const SliderMap& m, uint8_t role, float v, float mn, float mx, bool integer, float follow,
                    double beat, float& out, float& signal);
