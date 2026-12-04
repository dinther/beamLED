// Presets, palettes and settings, kept in NVS. Changes are saved a few seconds after the
// last edit, so dragging a slider doesn't wear the flash.
#pragma once
#include "slider_map.h"
#include "effects.h"
#include "palette.h"
#include "layout.h"
#include "config.h"

// Presets live in flash, one key each; RAM holds a small index of all of them and the most recently
// used ones whole (the cache). Palettes are small: all in RAM.
constexpr int MAX_PRESETS = 128;  // presets can be added up to this many
constexpr int MAX_PALETTES = 64;  // palettes can be added up to this many
constexpr int PRESET_CACHE = 12;  // presets held whole in RAM (the playing one and any with unsaved edits stay)

struct Preset {
    char name[20];
    uint8_t effect;
    uint8_t palette;
    uint8_t unusedSparkleBeat;  // was the preset's own Sparkle overlay timing; the overlay is
                                // global now (SparkleSettings). Kept so saved presets still load.
    uint8_t mirror;       // bit 0 Mirror Y: the second half of each row mirrors the first (only the
                          // first is rendered); bit 1 Mirror X: the last rows mirror the first. (In what was
                          // padding: older saves read as 0)
    float p[MAXP];
    float unusedSparkle;  // was the preset's own Sparkle overlay amount (see unusedSparkleBeat)
};
static_assert(sizeof(Preset) == 60, "Preset is saved as is: its size must not change");
// SPARKLE_THROUGH: each twinkle runs through the sparkle palette, first colour to last, over its life
constexpr uint8_t SPARKLE_GRID = 0x07, SPARKLE_BURST = 0x80, SPARKLE_THROUGH = 0x40;

struct Settings {
    uint8_t brightness;  // 0..255
    uint8_t current;     // preset; survives a power cut
    float gamma;
    uint32_t target;     // Art-Net destination (IPAddress as uint32)
};

// Beat sync per preset (stored apart from Preset so adding it kept existing presets)
enum Timing : uint8_t {
    TIMING_TIME,    // speeds in their own units (m/s, rpm, ...)
    TIMING_TEMPO,   // the same, scaled by bpm / 120
    TIMING_BEATS,   // the effect's cycle takes 2^beatsExp beats, locked to the beat grid
};

struct PresetSync {
    uint8_t timing;    // Timing
    uint8_t beatsExp;  // timing in beats: 0..6 = 1, 2, 4, ... 64 beats per cycle
    uint8_t reverse;   // timing in beats: cycle runs backwards
    uint8_t unusedSparkleColour;  // was the preset's own Sparkle overlay colours (now global)
    float pulse;       // brightness accent on each beat, 0..1
};
static_assert(sizeof(PresetSync) == 8, "PresetSync is saved as is: its size must not change");

// A Motion moves one of the preset's sliders back and forth by itself, between From and To,
// along a shape. Its period is one full there-and-back, in seconds or in beats (then it is on the
// beat grid: From on the bar at phase 0). It doesn't change the slider's own value.
enum MotionShape : uint8_t { SHAPE_SINE, SHAPE_LINEAR, SHAPE_EASE, SHAPE_HOLD, SHAPE_OVERSHOOT, SHAPE_BOUNCE,
                             SHAPE_RANDOM, SHAPE_MINMAX, SHAPE_JUMP, SHAPE_SAW, SHAPE_PULSE, NUM_SHAPES };
struct Motion {
    uint8_t target;    // 0 = off, else the effect's parameter + 1
    uint8_t shape;     // MotionShape
    uint8_t inBeats;   // the period in beats (2^beatsExp) instead of seconds
    uint8_t beatsExp;  // 0..6 = 1, 2, 4 ... 64 beats
    float from, to;    // the two ends, in the parameter's units
    float seconds;     // the period in seconds
    float phase;       // 0..1: where in the cycle it starts
};
constexpr int MOTIONS = 3;  // saves from when there were 2 load with the third off
// 0..1 (Overshoot goes a little beyond). cycle: how many whole cycles have gone by (Random's values
// come from it, so they are the same on every run and on the page); m: which motion (its own values).
float motionShape(uint8_t shape, float phase, uint32_t cycle = 0, int m = 0);

// Auto: the presets change by themselves, every so many seconds or bars (on the bar line), in order
// or shuffled, among the presets that are in it.
struct AutoSettings {
    uint8_t enabled;
    uint8_t inBars;   // the interval in bars (2^barsExp) instead of seconds
    int8_t barsExp;   // 0..6 = 1, 2, 4 ... 64 bars; -2, -1 = 1, 2 beats
    uint8_t shuffle;  // a random preset each time, not the next
    float seconds;    // the interval in seconds
    uint32_t unusedSkip;  // was In Auto, one bit per preset; now in the preset list
};

// The Sparkle overlay: twinkles on top of whatever preset plays (not on the Sparkle effect, which
// is twinkles itself). One for all presets, kept across preset changes.
struct SparkleSettings {
    float amount;    // 0 = off .. 1 = about 8% of the LEDs lit at a time
    uint8_t beat;    // low bits (SPARKLE_GRID): 0 = free; new twinkles start only every 1 = 1 beat,
                     // 2 = 1/2, 3 = 1/4, 4 = 1/8 beat, 5 = 2 beats, 6 = 4 beats (codes kept from when
                     // 1..4 were called 1/4 .. 1/32 notes); SPARKLE_BURST: short flashes, gone before the next tick
    uint8_t colour;  // 0 = white, 1 = the playing preset's palette, 2 + k = palette k
    float colourStep;  // 0 = random colours; else each new twinkle this far along the palette
                       // from the one before (added later: an 8-byte save loads it as 0)
    float life;        // s a twinkle lasts, free or on a timing without bursts (added later: older
                       // saves load it as 0, taken as the 1.2 s it was)
};

struct LinkSettings {
    uint8_t enabled;  // Ableton Link
    float bpm;        // own tempo when no peers (and the last tempo seen)
    float latencyMs;  // frames are rendered this much ahead, to land on the beat at the LEDs
};

extern Palette* palettes;  // [MAX_PALETTES], from the heap
extern int paletteCount;  // 1..MAX_PALETTES
// The vibes each palette fits (music_block.h: a set, bit k for the k-th on the mood ring), saved
// under "pvibes"; saved as a stretch of the ring before ("pvibe") or as colour schemes ("pscheme"):
// converted once
extern uint16_t paletteVibes[MAX_PALETTES];
extern int presetCount;  // 1..MAX_PRESETS
// A step pattern (the Strobe effect's drum machine): lane k's bit s = step s flashes. Every preset
// has one (kept, unused, when its effect has no steps). Saved under its own key.
constexpr int SEQ_LANES = 4, SEQ_STEPS = 32;
struct Steps {
    uint32_t lane[SEQ_LANES];
};
// What the music does to each slider of a preset (slider_map.h), saved with it under "smap"
struct PresetMaps {
    SliderMap m[MAXP];
};
void presetMapsDefault(PresetMaps& p);

// Everything of one preset: saved as one piece
struct PresetBody {
    Preset p;
    PresetSync sync;
    Motion motion[MOTIONS];
    Steps steps;
    PresetMaps maps;
};
void presetBodyDefault(PresetBody& b, const char* name);
void bodySetCharacter(PresetBody& b, uint8_t bits);  // the preset's own characters (0: its effect's)
void bodySetFollow(PresetBody& b, float f);

// Preset i as it plays (edits included), from the cache: read from flash when not there. The
// reference holds until another preset is fetched (it may take this one's place in the cache).
PresetBody& presetBody(int i);
// presets[i], presetSync[i], presetMotion[i][m], presetSteps[i], presetMaps[i]: parts of presetBody(i)
struct PresetList { Preset& operator[](int i) const { return presetBody(i).p; } };
struct PresetSyncList { PresetSync& operator[](int i) const { return presetBody(i).sync; } };
using MotionSet = Motion[MOTIONS];
struct PresetMotionList { MotionSet& operator[](int i) const { return presetBody(i).motion; } };
struct PresetStepsList { Steps& operator[](int i) const { return presetBody(i).steps; } };
struct PresetMapsList {
    PresetMaps& operator[](int i) const { return presetBody(i).maps; }
    explicit operator bool() const { return true; }
};
inline constexpr PresetList presets{};
inline constexpr PresetSyncList presetSync{};
inline constexpr PresetMotionList presetMotion{};
inline constexpr PresetStepsList presetSteps{};
inline constexpr PresetMapsList presetMaps{};

// From the index, without fetching the preset (its edits when it has any)
const char* presetName(int i);
uint8_t presetEffectOf(int i);
bool presetCached(int i);
// A copy of preset i as it plays, without changing the cache (the presets file)
void presetPeek(int i, PresetBody& out);
// A pattern to start from when a preset turns to an effect with steps and has none
void stepsDefault(Steps& s);
extern Settings settings;
extern LinkSettings linkSettings;
extern AutoSettings autoSettings;
// Changing preset: fade out, switch, fade in, this many beats in all (half each way); 0 = cut
constexpr float SWITCH_FADE_DEFAULT = 3, SWITCH_FADE_MAX = 4;
extern float switchFadeBeats;
extern SparkleSettings sparkleSettings;
// Live levels under the master Brightness: the effect (whatever preset plays) and the Sparkle
// overlay's twinkles, 0..255 each (255 = full). Saved like Brightness, under their own key.
struct Levels {
    uint8_t effect;
    uint8_t sparkle;
};
extern Levels levels;
// Palette lock: -1 = every preset plays its own palette, k = every preset plays palette k (its
// own setting untouched). Never saved: after a restart each preset has its own again.
extern int8_t paletteLock;
bool presetInAuto(int i);
void presetSetInAuto(int i, bool on);  // a setting, saved at once (not a preset edit)
uint8_t presetOriginOf(int i);  // 0 = the user's own, k + 1 = factory preset k
// The music's view of a preset. Its characters (CHAR_* bits): its own when set, else its effect's;
// kept in PresetSync's old sparkle-colour byte with bit 7 marking "set" (old values never had it).
// How far the music may move its sliders, 0..3 (1 = as the Music in setting says): kept in Preset's
// old sparkle amount as -(1 + follow) (old values were 0..1, so "not set" = 1).
uint8_t presetCharacter(int i);     // the one that counts
uint8_t presetCharacterOwn(int i);  // 0: the effect's
void presetSetCharacter(int i, uint8_t bits);  // 0: back to the effect's
float presetFollow(int i);
void presetSetFollow(int i, float f);

bool storeLoad();  // false: no presets saved (load the factory ones)
void storeEnsureOne();  // no presets at all (no factory ones either): one plain preset
void storeMarkDirty();
void storePoll();
uint32_t storeSaves();  // saves since power-up (for wear checks)
extern uint8_t paletteOrigin[MAX_PALETTES];  // 0 = the user's own, k + 1 = factory palette k
bool storeSettingsFound();    // the output settings (target, brightness, gamma) were in flash
// The factory presets as loaded and never changed since: their firmware's mark (else 0). A firmware
// with other factory presets loads its own then.
uint32_t storeFactoryMark();
bool storeListsChanged();     // the presets or palettes differ from the factory ones as loaded
uint32_t storeSaveFails();        // flash writes refused since power-up (NVS full)
const char* storeSaveFailKey();  // the last one's key
uint32_t storeMarks();  // changes marked for saving since power-up
int32_t storeDirtyMs(); // ms since the last change waiting to be saved, -1 = nothing waiting
void storeSaveLayout();
void storeSaveNow();  // write what changed straight away (before a restart)
void presetSetEffect(Preset& p, uint8_t effect);
// Editing the list (written at once). The engine has to follow: see engine.h.
int presetAdd(int from);          // a copy of preset 'from' at the end; its index, or -1 when full
int presetAppend(const PresetBody& b, uint8_t origin, bool inAuto);  // saved as it is; -1 when full
void presetReplace(int i, const PresetBody& b);  // preset i becomes b, saved (no edits left)
// A whole new list (a presets file, the factory ones): the presets are written one by one aside,
// then replace the old ones at once with the palettes; abort drops them. factoryMark: see above.
bool presetsStageBegin();
bool presetsStageAdd(const PresetBody& b, uint8_t origin, bool inAuto);
void presetsStageAbort();
bool presetsStageCommit(const Palette* pals, const uint16_t* vibes, const uint8_t* origins, int n, uint32_t factoryMark);
bool presetDelete(int i);         // never the last one
bool presetMove(int from, int to);
// Edits to a preset (sliders, effect, palette, timing, OSC) play at once but aren't saved until
// presetSave; presetRevert goes back to the saved version. A new name is an edit too: saving it
// makes a new preset of that name, and the original goes back to what was saved.
bool presetChanged(int i);   // differs from its saved version
int presetSave(int i, bool inPlace = false);  // the index that was saved (a new one for a new name), or -1
void presetSaveAll();
void presetRevert(int i);
void presetRename(int i, const char* name);  // an edit, until Save
const char* presetSavedName(int i);
bool presetFresh(int i);  // added and not saved since: Save keeps a new name in place
// Another effect for preset i: its parameters to that effect's defaults, its motions off
void presetChangeEffect(int i, uint8_t effect);
// The palette list (saved a few seconds later)
int paletteAdd(int from);   // a copy of palette 'from' at the end; its index, or -1 when full
bool paletteDelete(int k);  // never the last one; presets using it take the first palette
