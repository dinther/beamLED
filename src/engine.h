// Playback state shared between the render loop, the button and the web page.
#pragma once

// The presets, palettes and settings are changed by the web API (on the HTTP server's task) and
// used by the render loop: whoever changes or renders holds the lock. Recursive.
void engineLock();
void engineUnlock();
struct EngineLock {
    EngineLock() { engineLock(); }
    ~EngineLock() { engineUnlock(); }
    EngineLock(const EngineLock&) = delete;
    EngineLock& operator=(const EngineLock&) = delete;
};

void engineSelect(int preset);   // fades over to the preset (and switches on)
void engineSetOn(bool on);       // fades in / out
float engineAutoLeft();          // Auto: until the next change, in seconds or bars; -1 when not running
bool engineDeletePreset(int i);  // the preset list changes: the engine keeps its place
bool engineMovePreset(int from, int to);
bool engineOn();
void engineResetEffect();        // the current preset's effect changed
float engineFps();
float engineRenderMs();
float engineSendMs();      // Art-Net out, per frame
void engineArtNetStats(uint32_t& sent, uint32_t& failed, int& err, uint32_t& skipped);
// Frames dropped because the last was still going out; longest hand-over wait and send (us)
// since the last call
void engineArtNetTiming(uint32_t& dropped, uint32_t& waitMaxUs, uint32_t& sendMaxUs);
int engineCurrent();              // preset playing, or being faded to
void engineLayoutChanged();      // after editing `layout`: re-init positions, save

struct BeatTime;
const BeatTime& engineBeat();    // Ableton Link: tempo, beat, peers
void engineSetTempo(double bpm); // own tempo; with Ableton Link enabled, everyone's
void engineMotion(int m, float& phase, float& rate, uint32_t& cycle);
// A music Animation's recording since the last call (signal, result; 0..255, 20 a second): how many
int engineMotionTrace(int m, uint8_t* raw, uint8_t* out);  // the playing preset's motion m now
