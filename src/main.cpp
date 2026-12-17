// beamLED: standalone LED bar renderer (WT32-ETH01 -> Art-Net -> pixel controller).
// Effects work in real coordinates (metres) on the LEDs that exist, never on a dense grid.
#include <atomic>
#include <Arduino.h>

#include "button.h"
#include "artnet.h"
#include "config.h"
#include "effects.h"
#include "engine.h"
#include "link_clock.h"
#include "music_in.h"
#include "signal_map.h"
#include "net.h"
#include "osc.h"
#include "palette.h"
#include "store.h"
#include "web.h"

static CRGB leds[MAX_LEDS];
static CRGB lutWrap[256], lutLin[256];
static uint8_t outLut[256];
static float effState[MAXP];
static float motionAcc[MOTIONS];                    // time-based motions: cycles so far
static float motionNow[MOTIONS], motionRate[MOTIONS];  // for the page: phase now, cycles per second
static uint32_t motionCycles[MOTIONS], motionCycle[MOTIONS];
static SignalTrace motionTrace[MOTIONS];  // music Animations: the signal and the result, for the page  // whole cycles so far (time-based); the cycle now
static ArtNetOut artnet;

static bool isOn = true;
static float level = 0;      // master fade 0..1
static int pending = -1;     // preset to switch to once faded out
static bool fadingIn = false;  // after a preset switch, until back at full
static float fps = 0, renderMs = 0;

static LinkClock* linkClock = nullptr;  // created when Link is first enabled (never while disabled)
static BeatTime beat;              // where the music is, this frame
static uint32_t linkAloneSince = 0;
static int linkPeers = 0;

static const float FADE_ONOFF_S = 1.0f;

// ---------------------------------------------------------------- engine

static SemaphoreHandle_t engineMutex = nullptr;  // created first thing in setup()
// The render loop holds the lock for most of each frame and takes it again microseconds after
// letting go. The web server waiting for it runs on the other core, often busy with Art-Net just
// then, so it could lose that race every time: with 6000 LEDs the page and the API stopped
// answering altogether. So the render loop lets anyone waiting go first (up to 20 ms).
static TaskHandle_t renderTask = nullptr;  // the loop's task (setup() runs on it)
static std::atomic<int> lockWaiters{0};    // other tasks waiting for the lock
void engineLock() {
    if (xTaskGetCurrentTaskHandle() == renderTask) {
        for (int t = 0; lockWaiters.load() > 0 && t < 20; t++) vTaskDelay(1);
        xSemaphoreTakeRecursive(engineMutex, portMAX_DELAY);
        return;
    }
    lockWaiters++;
    xSemaphoreTakeRecursive(engineMutex, portMAX_DELAY);
    lockWaiters--;
}
void engineUnlock() { xSemaphoreGiveRecursive(engineMutex); }

static bool pendingByAuto = false;  // the change under way is Auto's: not one to remember
static bool pendingCut = false;     // the change under way is a cut (the music's, on the bar line)
int musicPlayingPalette = -1;       // the palette playing (the director's scheme may swap it in)

static void activate(int i) {
    settings.current = i;
    memset(effState, 0, sizeof(effState));
    memset(motionAcc, 0, sizeof(motionAcc));
    memset(motionCycles, 0, sizeof(motionCycles));
    // Remembered for a power cut when picked by hand; Auto's changes are not saved (each save would
    // wear the flash, and Auto carries on from the preset picked last anyway)
    if (!pendingByAuto) storeMarkDirty();
    pendingByAuto = false;
    Serial.printf("Preset %d: %s\n", i + 1, presets[i].name);
}

// Auto: how far it has come since the last change (any change, by hand too, starts it again)
static float autoAcc = 0;          // seconds
static double autoSlot = -1;       // bars: the stretch of N bars we are in (-1: not known yet)
static float autoLeft = -1;        // until the next change, in seconds or bars (-1: not running)

void engineSelect(int i) {
    if (i < 0 || i >= presetCount) return;
    pendingByAuto = false;  // by hand (Auto sets it again right after, for its own)
    autoAcc = 0;
    autoSlot = -1;
    isOn = true;
    pending = i != settings.current ? i : -1;
    if (pending >= 0) presetBody(pending);  // from flash now, not when the fade switches over
}

// Editing the preset list: the same preset keeps playing wherever it moves to
bool engineDeletePreset(int i) {
    if (!presetDelete(i)) return false;
    if (pending == i) pending = -1;
    else if (pending > i) pending--;
    if (settings.current > i) {
        settings.current--;
    } else if (settings.current == i) {  // the one playing is gone: its neighbour takes over
        if (settings.current >= presetCount) settings.current = presetCount - 1;
        memset(effState, 0, sizeof(effState));
    }
    return true;
}

bool engineMovePreset(int from, int to) {
    if (!presetMove(from, to)) return false;
    auto moved = [&](int k) {
        if (k == from) return to;
        if (from < to && k > from && k <= to) return k - 1;
        if (to < from && k >= to && k < from) return k + 1;
        return k;
    };
    settings.current = moved(settings.current);
    if (pending >= 0) pending = moved(pending);
    return true;
}

// The music's pick: a cut, and not remembered for a power cut (as Auto's)
static void selectByMusic(int i) {
    engineSelect(i);
    pendingByAuto = true;
    pendingCut = true;
}

void engineSetOn(bool on) { isOn = on; }
float engineAutoLeft() { return autoLeft; }

// The next preset for Auto: the next one in it, or a random other one (shuffle). -1: none to go to.
static int autoPick() {
    const int cur = pending >= 0 ? pending : settings.current;
    uint8_t in[MAX_PRESETS];
    int n = 0;
    for (int i = 0; i < presetCount; i++)
        if (presetInAuto(i) && i != cur) in[n++] = i;
    if (!n) return -1;
    if (autoSettings.shuffle) return in[esp_random() % n];
    for (int k = 1; k <= presetCount; k++) {
        const int i = (cur + k) % presetCount;
        if (presetInAuto(i) && i != cur) return i;
    }
    return -1;
}

// Every frame: change preset when the time is up, or when the beat crosses the next multiple of N bars
static void updateAuto(float dt) {
    const AutoSettings& a = autoSettings;
    if (!a.enabled || !isOn || pending >= 0) {
        autoAcc = 0;
        autoSlot = -1;
        autoLeft = -1;
        return;
    }
    bool due = false;
    if (a.inBars) {
        // Every 2^barsExp bars, or (barsExp -2, -1) every 1 or 2 beats; autoLeft in the same unit
        const bool beats = a.barsExp < 0;
        const double every = beats ? (a.barsExp == -2 ? 1 : 2) : (1 << a.barsExp);
        const double t = beats ? beat.beat : beat.beat / (beat.quantum > 0 ? beat.quantum : 4);
        const double slot = floor(t / every);
        if (autoSlot < 0) autoSlot = slot;
        else if (slot != autoSlot) due = true;
        autoLeft = (float)((slot + 1) * every - t);
    } else {
        autoAcc += dt;
        due = autoAcc >= a.seconds;
        autoLeft = a.seconds - autoAcc;
    }
    if (!due) return;
    const int next = autoPick();
    if (next >= 0) {
        engineSelect(next);  // also starts the count again
        pendingByAuto = true;
    }
    else autoAcc = 0, autoSlot = -1;
}
bool engineOn() { return isOn; }
void engineResetEffect() { memset(effState, 0, sizeof(effState)); }
float engineFps() { return fps; }
float engineRenderMs() { return renderMs; }
float engineSendMs() { return artnet.sendMs(); }
void engineArtNetStats(uint32_t& sent, uint32_t& failed, int& err, uint32_t& skipped) {
    sent = artnet.sent;
    failed = artnet.failed;
    err = artnet.lastErrno;
    skipped = artnet.skipped;
}
void engineArtNetTiming(uint32_t& dropped, uint32_t& waitMaxUs, uint32_t& sendMaxUs) {
    dropped = artnet.dropped;
    artnet.takeTiming(waitMaxUs, sendMaxUs);
}
int engineCurrent() { return pending >= 0 ? pending : settings.current; }
const BeatTime& engineBeat() { return beat; }
int engineMotionTrace(int m, uint8_t* raw, uint8_t* out) {
    return m >= 0 && m < MOTIONS ? motionTrace[m].take(raw, out) : 0;
}
void engineMotion(int m, float& phase, float& rate, uint32_t& cycle) {
    const bool ok = m >= 0 && m < MOTIONS;
    phase = ok ? motionNow[m] : 0;
    rate = ok ? motionRate[m] : 0;
    cycle = ok ? motionCycle[m] : 0;
}

void engineSetTempo(double bpm) {
    linkSettings.bpm = bpm < 20 ? 20 : (bpm > 999 ? 999 : bpm);
    if (linkClock) linkClock->setTempo(linkSettings.bpm);
    storeMarkDirty();
}

static void printLayout() {
    Serial.printf("Layout %u x %u, %.2f m rows, aspect %.1f%s, row universes:", layout.nx, layout.ny,
                  layout.length, layout.aspect, layout.measured ? " (measured rows)" : "");
    for (int b = 0; b < layout.ny; b++) Serial.printf(" %u", layout.rowUni[b]);
    Serial.println();
}

void engineLayoutChanged() {
    layoutSanitize(layout);
    effectsInit();
    memset(effState, 0, sizeof(effState));
    memset(leds, 0, sizeof(leds));
    storeSaveLayout();
    printLayout();
}

// Preset switch: out and in over Switch fade (beats, half each way), at the tempo now; 0 = a cut
static void updateFade(float dt) {
    const float half = pendingCut ? 0.f : switchFadeBeats * 30.f / fmaxf((float)beat.bpm, 20.f);  // s each way
    if (pending >= 0) {
        level -= half > 0 ? dt / half : 1.f;
        if (level > 0) return;
        level = 0;
        activate(pending);
        pending = -1;
        pendingCut = false;
        fadingIn = true;
        dt = 0;  // the first frame of the new preset starts from black (or full, with a cut)
    }
    if (fadingIn && isOn) {
        level = half > 0 ? fminf(1.f, level + dt / half) : 1.f;
        if (level >= 1) fadingIn = false;
        return;
    }
    fadingIn = false;
    const float target = isOn ? 1.f : 0.f;
    const float rate = dt / FADE_ONOFF_S;
    if (level < target) level = fminf(target, level + rate);
    else if (level > target) level = fmaxf(target, level - rate);
}

// Ableton Link, once a frame. As in Glow: Link sometimes stays alone while other apps see each
// other; only a fresh Link clears it, so while alone start afresh every 15 s.
static void updateLink() {
    // A Link that is never enabled is never created: no threads, no sockets, nothing on the
    // hotspot. Until then the board keeps its own beat at its own tempo.
    if (!linkClock && linkSettings.enabled && !netConfigMode()) {  // no Link in config mode
        const double from = beat.beat;
        linkClock = new LinkClock(linkSettings.bpm);
        linkClock->setBeat(from);
    }
    if (!linkClock) {
        static uint32_t prevUs = micros();
        const uint32_t nowUs = micros();
        beat.bpm = linkSettings.bpm;
        beat.beat += (nowUs - prevUs) * 1e-6 * linkSettings.bpm / 60.0;
        prevUs = nowUs;
        beat.quantum = 4;
        beat.phase = fmod(beat.beat, beat.quantum);
        beat.peers = 0;
        beat.link = false;
        return;
    }
    linkClock->enable(linkSettings.enabled);
    beat = linkClock->now(linkSettings.latencyMs);
    if (beat.peers != linkPeers) {
        Serial.printf("Ableton Link: %d peer%s\n", beat.peers, beat.peers == 1 ? "" : "s");
        linkPeers = beat.peers;
    }
    const uint32_t now = millis();
    if (!beat.link || beat.peers > 0) {
        linkAloneSince = 0;
    } else if (!linkAloneSince) {
        linkAloneSince = now;
    } else if (now - linkAloneSince > 15000) {
        linkClock->rejoin();
        linkAloneSince = now;
    }
}

// Brightness accent on each beat: full on the beat, decaying until the next; the bar's first
// beat is strongest
static float beatPulse() {
    const float depth = presetSync[settings.current].pulse;
    if (depth <= 0) return 1.f;
    const double whole = floor(beat.beat);
    const float f = (float)(beat.beat - whole);
    double inBar = fmod(whole, beat.quantum);
    if (inBar < 0) inBar += beat.quantum;
    const float peak = inBar < 0.5 ? 1.f : 0.75f;
    return 1.f - depth + depth * peak * expf(-f * 5.f);
}

static void renderFrame(float dt) {
    Preset& p = presets[settings.current];
    const PresetSync& y = presetSync[settings.current];
    // The palette lock, when on, overrides each preset's own palette (without changing it)
    int pk = paletteLock >= 0 && paletteLock < paletteCount ? paletteLock : p.palette;
    // The director's vibe (a position on the mood ring): the preset's palette when its stretch
    // covers it, else one whose stretch does (chosen alike on every box), else the nearest; the
    // palette lock set by hand wins. Only for presets the music may pick (a character set): the
    // others keep their own colours
    if (paletteLock < 0 && presetCharacter(settings.current)) pk = musicVibePalette(pk, paletteVibes, paletteCount);
    musicPlayingPalette = pk;
    const Palette& pal = palettes[pk < paletteCount ? pk : 0];
    // The palette tables are rebuilt only when the palette changes
    static Palette built;
    static bool have = false;
    if (!have || memcmp(&built, &pal, sizeof(pal)) != 0) {
        buildLut(pal, lutWrap, true);
        buildLut(pal, lutLin, false);
        built = pal;
        have = true;
    }
    const EffectDef& e = EFFECTS[p.effect < NUM_EFFECTS ? p.effect : 0];
    // Following the tempo (or in beats), the other motion runs at bpm/120 times the set speed
    const float edt = y.timing != TIMING_TIME ? dt * (float)beat.bpm / 120.f : dt;
    const float cycleBeats = y.timing == TIMING_BEATS && e.cycle ? (float)(1 << y.beatsExp) : 0.f;
    // Motions move sliders back and forth: the effect gets the moved values, the preset keeps its own
    float pp[MAXP];
    memcpy(pp, p.p, sizeof(pp));
    uint32_t animated = 0;  // sliders with an Animation (the music leaves their position alone)
    uint32_t linked = 0;    // sliders an Animation moves by the music (left to it)
    for (int m = 0; m < MOTIONS; m++) {
        const Motion& mo = presetMotion[settings.current][m];
        motionRate[m] = 0;
        if (!mo.target || mo.target > e.n) continue;
        // While the director chooses the looks, it moves the sliders: Animations in seconds or beats
        // wait (those by the music still run). Standalone, without the director, they play as ever.
        if (mo.inBeats != 2 && musicPicking()) continue;
        float ph;
        uint32_t cycle;
        if (mo.inBeats == 2) {  // by the music: the source (beatsExp) from From to To, no shape
            ph = musicSource(mo.beatsExp, beat.beat);
            motionNow[m] = ph;  // the raw signal, for the page
            // source range (Phase .. Seconds; above 1 = 1), filter, curve, toggle (in the shape byte)
            static SignalMapState mapState[MOTIONS];
            ph = signalMap(mapState[m], ph, mo.shape, mo.phase, mo.seconds <= 1 ? mo.seconds : 1, dt);
            motionTrace[m].add(motionNow[m], ph, millis());  // for the page: how lively it is
            motionCycle[m] = 0;
            animated |= 1u << (mo.target - 1);
            linked |= 1u << (mo.target - 1);
            const ParamDef& d = e.params[mo.target - 1];
            float v = constrain(mo.from + (mo.to - mo.from) * ph, d.min, d.max);
            if (d.step >= 1) v = roundf(v);
            pp[mo.target - 1] = v;
            continue;
        }
        if (mo.inBeats) {  // on the beat grid
            const double per = 1 << mo.beatsExp, x = beat.beat / per + mo.phase;
            ph = (float)(x - floor(x));
            cycle = (uint32_t)(int64_t)floor(x);
            motionRate[m] = (float)(beat.bpm / 60.0 / per);
        } else {  // in time (following the tempo when the preset does)
            motionAcc[m] += edt / mo.seconds;
            const float whole = floorf(motionAcc[m]);
            motionCycles[m] += (uint32_t)whole;
            motionAcc[m] -= whole;
            ph = motionAcc[m] + mo.phase;
            cycle = motionCycles[m] + (uint32_t)floorf(ph);
            ph -= floorf(ph);
            motionRate[m] = (dt > 0 ? edt / dt : 1.f) / mo.seconds;
        }
        motionNow[m] = ph;
        animated |= 1u << (mo.target - 1);
        motionCycle[m] = cycle;
        const ParamDef& d = e.params[mo.target - 1];
        float v = mo.from + (mo.to - mo.from) * motionShape(mo.shape, ph, cycle, m);
        v = constrain(v, d.min, d.max);
        if (d.step >= 1) v = roundf(v);
        pp[mo.target - 1] = v;
    }
    // The music's intensity moves speed, contrast and background (on top of the Animations)
    musicDrive(p.effect < NUM_EFFECTS ? p.effect : 0, e, pp, cycleBeats > 0, animated, linked, beat.beat);
    effectsToUnits(e, pp);  // lengths and speeds from % of the layout's shorter side to its units
    Ctx c{pp, edt, effState, lutWrap, lutLin, leds, beat.beat, (float)beat.bpm, cycleBeats, y.reverse != 0,
          presetSteps[settings.current].lane, levels.effect / 255.f};
    effectsRender(e, c, (p.mirror & 1) != 0);  // Mirror Y: only the first half of each row rendered
    if (p.mirror & 2) {  // Mirror X: the last rows the mirror image of the first
        const int nx = layout.nx, ny = layout.ny;
        for (int b = 0; b < ny / 2; b++) memcpy(leds + (ny - 1 - b) * nx, leds + b * nx, nx * sizeof(CRGB));
    }
    // Effect brightness: the effect alone, before the overlay's twinkles go on top (an effect that
    // applies it itself, Strobe, has done so)
    if (levels.effect < 255 && !e.ownLevel) {
        const int L = levels.effect, n = layoutLeds();
        for (int i = 0; i < n; i++) leds[i] = CRGB(leds[i].r * L / 255, leds[i].g * L / 255, leds[i].b * L / 255);
    }
    // The Sparkle overlay, the same over every preset (not on the Sparkle effect itself)
    const SparkleSettings& sk = sparkleSettings;
    // While the director chooses the looks, it sets the sparkle: twinkles in the playing palette
    if (!e.ownSparkle && musicPicking()) {
        float amount, life;
        musicSparkle(amount, life);
        if (amount > 0.005f)
            sparkleOverlay(leds, amount, dt, lutWrap, beat.beat, (float)beat.bpm, 0, false, 0, nullptr, life, levels.sparkle);
    } else if (!e.ownSparkle && sk.amount > 0) {
        // Its colours: white, the playing preset's palette, or another palette (its table on the
        // heap, rebuilt only when that palette changes)
        // Through the palette: the same palette as a ramp (first colour to last), not a loop
        const bool through = (sk.beat & SPARKLE_THROUGH) != 0 && sk.colour >= 1;
        const CRGB* lut = nullptr;
        const CRGB* ramp = nullptr;
        if (sk.colour == 1) {
            lut = lutWrap;
            if (through) ramp = lutLin;
        } else if (sk.colour >= 2 && sk.colour - 2 < paletteCount) {
            static CRGB* spLut = nullptr;     // loop
            static CRGB* spLutLin = nullptr;  // ramp
            static Palette* spBuilt = nullptr;
            static bool spHave = false;
            if (!spLut) spLut = (CRGB*)malloc(256 * sizeof(CRGB));
            if (!spLutLin) spLutLin = (CRGB*)malloc(256 * sizeof(CRGB));
            if (!spBuilt) spBuilt = (Palette*)calloc(1, sizeof(Palette));
            const Palette& sp = palettes[sk.colour - 2];
            if (spLut && spLutLin && spBuilt) {
                if (!spHave || memcmp(spBuilt, &sp, sizeof(sp)) != 0) {
                    buildLut(sp, spLut, true);
                    buildLut(sp, spLutLin, false);
                    *spBuilt = sp;
                    spHave = true;
                }
                lut = spLut;
                if (through) ramp = spLutLin;
            }
        }
        // Ticks per beat by timing code: 1..4 = every 1, 1/2, 1/4, 1/8 beat; 5 = every 2 beats, 6 = every 4
        static const float DIV[7] = {0, 1, 2, 4, 8, 0.5f, 0.25f};
        const int grid = sk.beat & SPARKLE_GRID;
        const float div = grid <= 6 ? DIV[grid] : 0;
        sparkleOverlay(leds, sk.amount, dt, lut, beat.beat, (float)beat.bpm, div, (sk.beat & SPARKLE_BURST) != 0, sk.colourStep,
                       ramp, sk.life, levels.sparkle);
    }
}

// Gamma, brightness and fade in one table. The fade is squared so it looks even to the eye.
static void buildOutLut() {
    // The music: accents, hits, builds, and the LEDs' role from the director (off .. lead)
    const float B = musicBrightness(settings.brightness, beat.beat) / 255.f * level * level * beatPulse() * musicLevel() * musicRoleLevel(MUSIC_GROUP_LED);
    // The gamma curve (256 powf) only when gamma changes; brightness and fade every frame
    static float gamma = -1, curve[256];
    if (settings.gamma != gamma) {
        gamma = settings.gamma;
        for (int v = 0; v < 256; v++) curve[v] = powf(v / 255.f, gamma) * 255.f;
    }
    for (int v = 0; v < 256; v++) outLut[v] = (uint8_t)(curve[v] * B + 0.5f);
}

// ---------------------------------------------------------------- button

// The button (button.h, the same as LaserNode's): short press: Auto off, and next preset (or on).
// Double press: Auto on (and the lights on). Long press: on/off
static void buttonAutoOff() {
    if (!autoSettings.enabled) return;
    autoSettings.enabled = 0;
    storeMarkDirty();
    webChanged();
    Serial.println("Auto off");
}
static const ButtonActions BUTTON = {
    []() {  // picking by hand ends Auto
        buttonAutoOff();
        if (!isOn) engineSetOn(true);
        else engineSelect(((pending >= 0 ? pending : settings.current) + 1) % presetCount);
    },
    []() {
        engineSetOn(true);
        if (!autoSettings.enabled) {
            autoSettings.enabled = 1;
            storeMarkDirty();
            webChanged();
            Serial.println("Auto on");
        }
    },
    []() { engineSetOn(!isOn); },
};
static void pollButton() { buttonPoll(BUTTON); }

// ---------------------------------------------------------------- main

void setup() {
    engineMutex = xSemaphoreCreateRecursiveMutex();
    renderTask = xTaskGetCurrentTaskHandle();
    Serial.begin(115200);
    Serial.println("\nbeamLED starting");
    // The button held at power-on: config mode (hotspot and web page only, no Art-Net)
    const bool config = buttonBegin(cfg::BUTTON_PIN);
    if (!storeLoad()) {
        if (webLoadFactory(true, storeSettingsFound())) Serial.println("No presets saved: the factory presets");
    } else if (storeFactoryMark() && storeFactoryMark() != webFactoryMark()) {
        // the factory presets of another firmware, never changed: this one's
        if (webLoadFactory(false, true)) Serial.println("Factory presets of this firmware");
    }
    storeEnsureOne();
    netLoad();
    musicLoad("beamled");
    musicSetGroup(MUSIC_GROUP_LED);
    musicLimitsForget();
    effectsInit();
    netBegin(config);
    artnet.begin();
    webBegin();
    printLayout();
    Serial.printf("Preset %d, Art-Net to %s\n", settings.current + 1,
                  IPAddress(settings.target).toString().c_str());
}

void loop() {
    netLoop();
    webHandle();
    {
        EngineLock lock;
        pollButton();
        storePoll();
    }
    oscLoop();  // takes the lock itself
    musicLoop(netCanSend());  // sACN in: its own state only

    // Between frames the core already idles: webHandle() sleeps 1 ms while no browser is
    // connected (WebServer's null delay). Frames keep to a steady 1/FPS grid, so that sleep
    // making one frame a little late doesn't slow the rate; dt is the real time between frames.
    static const uint32_t PERIOD = 1000000u / cfg::FPS;
    static uint32_t due = micros(), prev = micros();
    const uint32_t now = micros();
    if ((int32_t)(now - due) < 0) return;
    due = now - due > 2 * PERIOD ? now + PERIOD : due + PERIOD;  // fell far behind: start afresh
    const float dt = fminf((now - prev) / 1e6f, 0.1f);
    prev = now;

    uint32_t t0, t1;
    {
        EngineLock lock;  // the web API waits for the frame, not the other way round
        updateLink();
        // The director's beat, while its clock is valid
        if (musicClock(beat.beat, beat.bpm, dt, linkSettings.latencyMs)) {
            beat.quantum = 4;
            beat.phase = fmod(beat.beat, 4.0);
            if (beat.phase < 0) beat.phase += 4;
        }
        musicUpdate(dt);  // intensity, accents, hits, the look
        if (musicPicking()) {  // the music chooses the looks; Auto waits
            const int want = isOn ? musicPick(pending >= 0 ? pending : settings.current) : -1;
            if (want >= 0) selectByMusic(want);
        } else {
            musicPick(-1);  // starts afresh next time
            updateAuto(dt);
        }
        updateFade(dt);
        t0 = micros();
        if (netOtaActive()) return;  // keep the network free for the update
        if (level > 0) renderFrame(dt);
        if (level > 0) musicFlashLeds(leds, layoutLeds());  // a drop's white flash
        else memset(leds, 0, layoutLeds() * sizeof(CRGB));
        // The page's live preview: the colours as rendered, dimmed as the output is (no gamma)
        if (oscPreviewWanted())
            oscPreviewFrame(leds, layout.nx, layout.ny, musicBrightness(settings.brightness, beat.beat) / 255.f * level * level * beatPulse() * musicLevel() *
                                                            musicRoleLevel(MUSIC_GROUP_LED));
        buildOutLut();
        t1 = micros();
        const IPAddress to(settings.target);
        if (netCanSendTo(to)) artnet.send(to, leds, outLut);  // handed to its task
        else if (netCanSend()) artnet.skipped++;
    }

    // A frame that ran into the next one (a big layout, a heavy effect): give way for a moment, or
    // the loop takes the engine lock again at once and the web server (on the other core, waiting
    // for it) never gets in: with 6000 LEDs the page and the API stopped answering altogether
    if ((int32_t)(micros() - due) >= 0) vTaskDelay(1);

    // Stats, smoothed
    renderMs += ((t1 - t0) / 1000.f - renderMs) * 0.05f;
    fps += (1.f / fmaxf(dt, 0.001f) - fps) * 0.05f;
    static uint32_t lastLog = 0;
    if (millis() - lastLog > 10000) {
        lastLog = millis();
        Serial.printf("%.1f fps, render %.1f ms, heap %u\n", fps, renderMs, ESP.getFreeHeap());
    }
}
