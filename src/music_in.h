// Music in: the Beatline director's music block over sACN (E1.31), multicast or unicast.
//
// The block (17 channels from its start address; the design doc "Rekordbox export: what's in it
// and how it maps to DMX" has the full list):
//    1 BPM 60 + v/2      2 beat phase 0..255    3 beat in phrase (beat in bar = v % 4)
//    4 phrase bars       5 types                6 seed            7 energy    8 next energy
//    9 hue              10 roles + flags (bit 6 clock valid, bit 7 fill-in)
//   11 section + flags  12 intensity           13 build          14 event   15 event count
//   16 next event       17 accents (bit 0 kick, 1 snare, 2 hat)
// While the block is fresh and its clock valid, the board's beat follows it (tempo and the beat
// in the bar); otherwise the board keeps its own clock (or Ableton Link), carrying on from there.
#pragma once
#include <Arduino.h>

struct BeatTime;

constexpr int MUSIC_CHANNELS = 17;

struct MusicSettings {
    uint8_t enabled = 0;
    uint16_t universe = 100;  // sACN numbering, 1..63999 (100: clear of the LED rows on 0-29)
    uint16_t address = 1;   // the block's start address, 1..512 - 16
    float depth = 1;        // how far the music moves the sliders: 0 = not at all, 1 = normal, up to 3
                            // (added later: a 6-byte save loads it as 1)
    uint8_t pick = 0;       // the music picks the look: on each new section, build or phrase, a
                            // preset (one In Auto) whose effect has the section's character
};
extern MusicSettings musicSettings;

void musicLoad();             // from NVS (own key), before the network starts
void musicSave();             // straight away (settings change rarely)
void musicLoop();             // from loop(): opens the socket once the network is up, takes packets in
// Once a frame, after Link / the own clock: while the block's clock is valid, `beat` follows it
// (`aheadMs` later, as Link's frames). dt: seconds since the last frame.
void musicClock(BeatTime& beat, float dt, float aheadMs);
bool musicClockActive();      // the beat follows the block this frame
bool musicFresh();            // a block arrived in the last second
const uint8_t* musicBlock();  // the last block, MUSIC_CHANNELS values (zeros before any)
// The music's intensity (channel 12) as the sliders follow it, 0..1, smoothed; 0.5 (the preset as
// it is) without a fresh block with an analysis
float musicIntensity();
// Once a frame, before rendering: speed, contrast, softness and background sliders of effect `e`
// in pp (after the preset's Animations) moved by the intensity, inside each slider's range.
// beatsTiming: the effect's speed slider is replaced by the beat cycle and left alone.
// Speed x0.25 .. x4, contrast and softness +-50% of the range, background +-30%.
struct EffectDef;
void musicDrive(int e, const EffectDef& def, float* pp, bool beatsTiming, float dt);
// For the page: the sliders the last frame moved (bit j = slider j) and their values, in the
// sliders' units; effect: which effect they belong to
uint32_t musicDriven(int& effect, float* out);  // out: MAXP values
// Once a frame: the preset the music wants now (a cut on the bar line), or -1 to leave it. Only
// while picking is on and a fresh block with an analysis and a valid clock comes in.
int musicPick(int current);
bool musicPicking();          // the music is choosing the looks (Auto waits)
uint32_t musicPackets();      // blocks taken in since power-up
uint32_t musicSource();       // the sender's IPv4 address (as IPAddress's uint32), 0 before any
String musicStatusText();     // one line for the page
