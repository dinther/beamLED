// Music block: the Beatline director's music block over sACN (E1.31), as every box reads it.
//
// SHARED: this file and music_block.cpp are the same, byte for byte, in every box's firmware
// (beamLED, LaserNode, ...). Change them in one place and copy them over; nothing in them knows
// the box. What a box does with the music (its sliders, its looks) lives in its own files.
//
// The block, 17 channels from its start address (the design doc "Rekordbox export: what's in it
// and how it maps to DMX" has the full list):
//    1 BPM 60 + v/2      2 beat phase 0..255    3 beat in phrase (beat in bar = v % 4)
//    4 phrase bars       5 types                6 seed            7 energy    8 next energy
//    9 vibe (1 + ring position, 0 none)    10 roles + flags (bit 6 clock valid, bit 7 fill-in)
//   11 section + flags (bits 0-2 section: 1 breakdown, 2 bass break, 3 groove, 4 full; bit 3
//      vocals; bit 4 grid unsure; bit 7 analysis present)
//   12 intensity        13 build              14 event          15 event count
//   16 next event       17 accents (bit 0 kick, 1 snare, 2 hat)
//
// Once a frame a box calls musicLoop (packets in), musicClock (its beat follows the block's
// while the clock is valid) and musicUpdate (intensity, accents, hits, the look), then reads
// what it needs.
#pragma once
#include "slider_map.h"
#include <Arduino.h>

// 25 channels: the 17 below plus 18-21 volume, low, mid, high (rekordbox's waveform, every frame)
// and 22-25 the stem levels drums, bass, other, vocals (per bar). A block of only the first 17 (an
// older director) is taken too: the rest read 0
constexpr int MUSIC_CHANNELS = 25, MUSIC_CHANNELS_MIN = 17;

struct MusicSettings {
    uint8_t enabled = 0;
    uint16_t universe = 100;  // sACN numbering, 1..63999 (100: clear of LED universes 0-29)
    uint16_t address = 1;     // the block's start address, 1..512 - 16
    float depth = 1;          // how far the music moves the box's sliders: 0 = not at all, 1 = normal, up to 3
    uint8_t pick = 0;         // the music picks the look (on each new section, build or phrase)
    float accents = 0.4f;     // brightness pulse on kick / snare / hat: 0 = none, 1 = full
    uint8_t hits = 1;         // drop: a flash on the downbeat; one-bar stop: that bar blacked out
    uint8_t ignoreRoles = 0;  // 1: the director's roles are ignored, the box always plays as lead (to try
                              // a preset); 0 in older saves (the byte was padding), so roles are followed
    SliderMap level{SM_OFF, 0, 0, 255, 0, 0};  // what the music does to the box's brightness (off in older saves)
};
extern MusicSettings musicSettings;

// Settings under NVS key "music" in the box's own namespace; older, shorter saves load what they hold
void musicLoad(const char* nvsNamespace);
void musicSave();

// Packets in. netUp: the box has a network address. Opens the socket (UDP 5568) and joins the
// universe's multicast group (239.255.hi.lo); unicast to the box works too.
void musicLoop(bool netUp);

// The beat: while the block is fresh and its clock valid, beat (beats since some origin) and bpm
// follow it, `aheadMs` later (the box's output latency); the beat in the bar matches the block's,
// pulled in gently. Returns whether it did; otherwise beat and bpm are left to the box's own clock,
// which carries on from where this left them.
bool musicClock(double& beat, double& bpm, float dt, float aheadMs);
bool musicClockActive();

// Once a frame, after musicClock: intensity, accents, hits and the look for this frame
void musicUpdate(float dt);

bool musicFresh();            // a block arrived in the last second
bool musicAnalysed();         // fresh, and the track has an audio analysis (channels 11-17)
const uint8_t* musicBlock();  // the last block, MUSIC_CHANNELS values (zeros before any)
float musicBpm();             // the block's tempo
float musicIntensity();       // 0..1, smoothed over ~0.4 s; 0.5 without an analysis
float musicBuild();           // 0 outside a build, rising to 1 at the drop it leads into
float musicLevel();           // brightness multiplier 0..1: accents, a stop's blackout, a build's rise
float musicFlash();           // a drop's flash, 1 on the downbeat falling to 0 over one beat
float musicDrum(int d);       // 0 kick, 1 snare, 2 hat: 1 on its hit, dying away (0 without)
const char* musicLastHit();   // "drop", "stop" or ""
// The vibe: where the music sits on the mood ring, as the director sends it (channel 9: 1 + its
// position, 0 none; music.py RING). 0..255 is once round: Serene 0, Fresh 16, Warm 32, Euphoric 64,
// Energetic 96, Intense 128, Moody 160, Dark 192, Dreamy 224, back to Serene. Each palette carries a
// set of those nine vibes (bit k: the k-th in that ring order, Serene bit 0 .. Dreamy bit 8;
// MUSIC_VIBE_ALL: all of them); while a vibe comes in every box plays palettes whose set holds the
// named vibe nearest to it, chosen alike
constexpr int MUSIC_VIBES = 9;
constexpr uint16_t MUSIC_VIBE_ALL = 0x01FF;
int musicVibe();                     // -1 none, else 0..254
const char* musicVibeName(int pos);  // the nearest named vibe ("none" for -1)
int musicVibeIndex(int pos);         // the nearest named vibe's bit (0..8)
int musicChooseVibe(int n);          // one of n by the phrase seed (every box the same): 0..n-1
bool musicVibeCovers(uint16_t set, int pos);
int musicVibeGap(uint16_t set, int pos);  // steps round the ring to the set's nearest vibe (0: in it)
// The palette to play: own when its set holds the vibe, else one whose set does (chosen), else
// one of the nearest sets; own when no vibe comes in. A hand lock is the box's: it doesn't ask
int musicVibePalette(int own, const uint16_t* sets, int n);
// A stretch of the ring as saved before the sets (from | to << 8, clockwise; 0xFF00 the whole
// ring): the vibes inside it (the nearest one to its middle when none is)
uint16_t musicVibeFromStretch(uint16_t stretch);
// From the colour schemes before the ring (bit s: 1 Warm 2 Fire 3 Dusk 4 Cool 5 Ice 6 Nature
// 7 White 8 Party) and LaserNode's vibe tags (calm 1, flowing 2, beat 4, build 8, ambient 128):
// the vibes they meant (all when none)
uint16_t musicVibeFromOld(uint16_t schemes, uint8_t tags);
uint16_t musicVibeByName(const char* name);  // a palette never given vibes: from its name

// Who plays: the director's role for a group (channel 10 bits 0-5; MUSIC_GROUP_*): 0 off,
// 1 ambient, 2 support, 3 lead. Lead (play as normal) without a fresh block. The level a box plays
// at for it: off 0, ambient 0.35, support 0.7, lead 1; it changes on the bar line, as the role.
enum : uint8_t { MUSIC_GROUP_LED = 0, MUSIC_GROUP_LASER = 1, MUSIC_GROUP_MOVERS = 2 };
enum : uint8_t { MUSIC_ROLE_OFF = 0, MUSIC_ROLE_AMBIENT = 1, MUSIC_ROLE_SUPPORT = 2, MUSIC_ROLE_LEAD = 3 };
uint8_t musicRole(uint8_t group);
float musicRoleLevel(uint8_t group);
const char* musicRoleName(uint8_t role);
// The music as signals for a box's Animations (Period in: Music), 0..1 each:
//   0 Intensity  1 Build (rising into a drop)  2 Kick  3 Snare  4 Hat (1 on the hit, dying away)
//   5 Beat (through each beat)  6 Bar (through each bar)  7 Section (breakdown 0, bass break 1/3,
//   groove 2/3, full 1)  8 Event (a new value, the same on every box, on each event, held)
//   9 Drop (1 on a drop's downbeat for a quarter beat, then down over a beat)  10 Phrase (through each phrase)
//  11 Countdown (rises over the 8 bars before the next event)  12 Fill-in (rekordbox: a change is coming)
//  13 Vocals (on or off)  14 Energy and 15 Next energy (rekordbox, per phrase)  16 Role (this box's: off 0
//  .. lead 1)  17 Vibe (the position on the mood ring)  18 Tempo (60 .. 180 BPM)  19 Stop (1 for the
//  stopped bar)  20 Volume  21 Low  22 Mid  23 High  24 Drums  25 Bass  26 Other  27 Vocal level
//  28 Playing (1 while the director plays a track; 0 when paused, between tracks or not sending for a
//  second)  29 Avg volume (Volume over the last 5 seconds; no music or not playing counts as 0, so it fades out)
//  Playing and Avg volume count without music too (they say there is none)
constexpr int MUSIC_SOURCES = 30;
bool musicSourceWithoutMusic(int src);  // Playing, Avg volume: valid while no music comes in
void musicSetGroup(uint8_t group);  // this box's group (MUSIC_GROUP_*), for the Role source
float musicSource(int src, double beat);  // beat: the box's beat count (Beat, Bar)

// Fires a hit now as if the block had sent it ("drop" or "stop"), to judge it without waiting for
// the music. Needs the block's clock to be followed (musicClockActive) and an analysis, as real hits.
void musicTestHit(const char* kind);

// The look: what kind of look the section asks for (MUSIC_CHAR_*), and a key that changes on a
// new character or a new phrase (when a box picks a new look). 0 while not picking.
enum : uint8_t { MUSIC_CHAR_CALM = 1, MUSIC_CHAR_FLOWING = 2, MUSIC_CHAR_BEAT = 4, MUSIC_CHAR_BUILD = 8,
                 MUSIC_CHAR_HIT = 16 };
bool musicPicking();          // picking is on and the block is fresh, analysed and its clock valid
uint8_t musicCharacter();
uint32_t musicLookKey();
const char* musicCharName(uint8_t c);
// Choosing among n candidates by the phrase seed, so every play of a track looks the same and
// every box agrees: 0..n-1
int musicChoose(int n);

uint32_t musicPackets();      // blocks taken in since power-up
uint32_t musicSource();       // the sender's IPv4 address (as IPAddress's uint32), 0 before any
String musicStatusText();     // one line for a page
