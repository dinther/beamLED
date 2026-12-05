#include "slider_map_json.h"
#include "signal_map.h"
#include "web.h"

#include <ArduinoJson.h>
#include <esp_http_server.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <lwip/sockets.h>
#include <nvs.h>

#include "effects.h"
#include "engine.h"
#include "link_clock.h"
#include "signal_map.h"
#include "music_in.h"
extern int musicPlayingPalette;
#include "net.h"
#include "osc.h"
#include "config.h"
#include "store.h"
#include "web_page.h"
#include "factory_settings.h"

static bool restartRequested = false;

// Why the board last started: power-on is normal; brown-out, watchdog or crash means trouble
static const char* resetReasonText() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: return "power-on";
        case ESP_RST_SW: return "restart";  // OTA update, network settings, Restart button
        case ESP_RST_PANIC: return "crash";
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT: return "watchdog";
        case ESP_RST_BROWNOUT: return "brown-out";
        case ESP_RST_DEEPSLEEP: return "wake";
        case ESP_RST_EXT: return "reset pin";
        default: return "unknown";
    }
}
// Counts changes the page shows but OSC doesn't carry (names, the preset list, layout, ...):
// open pages reload when it moves. Values (brightness, sliders, colours) reach them as OSC.
static volatile uint32_t revision = 0;
void webChanged() { revision = revision + 1; }
static uint32_t restartAt = 0;

static String hexColour(const CRGB& c) {
    char b[8];
    snprintf(b, sizeof(b), "#%02x%02x%02x", c.r, c.g, c.b);
    return b;
}

static CRGB parseColour(const char* s) {
    if (!s || s[0] != '#') return CRGB::Black;
    return CRGB((uint32_t)strtoul(s + 1, nullptr, 16));
}

// The web page and its API are served by the ESP-IDF HTTP server (osc.cpp runs it, on port 80,
// with OSCQuery), on its own task on core 0: several connections at once, so a browser's idle
// spare connection never holds up a request, and nothing here ever holds up a frame. Each API
// handler runs under the engine lock and only records its reply, which goes out after the lock
// is released.
static httpd_req_t* rq = nullptr;  // the request being handled
static String rqBody, rqQuery;
static int replyCode = 0;
static const char* replyType = "text/plain";
static String replyBody;
static bool replyCache = false;  // the same for this firmware build: may be cached for good
// A JSON reply is kept as the document and written out in 1 KB pieces as it is serialised: a
// 16 KB String needs one free block that big, and when the heap is in pieces it stops growing
// and the reply goes out cut off.
static JsonDocument replyDoc;
static bool replyJson = false;
// A flash partition sent raw (the core dump), 1 KB at a time, after the engine lock is let go
static const esp_partition_t* replyPart = nullptr;
static int routeHeap[32];                   // per API route: the most heap its reply took while built
static void routeHeapJson(JsonObject o);    // those, by path (after the routes)

static void reply(int code, const char* type, const String& body) {
    replyCode = code;
    replyType = type;
    replyBody = body;
    replyJson = false;
}

static bool hasArg(const char* key) {
    char v[48];
    return httpd_query_key_value(rqQuery.c_str(), key, v, sizeof(v)) == ESP_OK;
}

static String arg(const char* key) {
    char v[48];
    return httpd_query_key_value(rqQuery.c_str(), key, v, sizeof(v)) == ESP_OK ? String(v) : String();
}

static void sendJson(JsonDocument& d) {
    replyCode = 200;
    replyType = "application/json";
    replyBody = String();
    replyDoc = std::move(d);
    replyJson = true;
}

// Serialised JSON straight into the HTTP reply, 1 KB at a time
struct ChunkOut {
    httpd_req_t* req;
    char buf[1024];
    size_t n = 0;
    esp_err_t err = ESP_OK;
    void flush() {
        if (n && err == ESP_OK) err = httpd_resp_send_chunk(req, buf, n);
        n = 0;
    }
    // Sent when the next byte doesn't fit, so the last byte written is always still here
    size_t write(uint8_t c) {
        if (n == sizeof(buf)) flush();
        buf[n++] = (char)c;
        return 1;
    }
    size_t write(const uint8_t* s, size_t len) {
        for (size_t i = 0; i < len; i++) write(s[i]);
        return len;
    }
    void print(const char* s) { write((const uint8_t*)s, strlen(s)); }
    char unwrite() { return n ? buf[--n] : 0; }  // takes back the last byte (a closing ] or }, to add more)
};
// More members written after the reply document, each list item from a small document of its own:
// a reply with every preset in one document took ~29 KB at once, and memory that low starved Link
static void (*replyTail)(ChunkOut&) = nullptr;

static bool readBody(JsonDocument& d) {
    if (deserializeJson(d, rqBody)) {
        reply(400, "text/plain", "bad JSON");
        return false;
    }
    return true;
}

// The Sparkle overlay, one for all presets
static void sparkleJson(JsonObject o) {
    o["amount"] = sparkleSettings.amount;
    o["beat"] = sparkleSettings.beat & SPARKLE_GRID;  // 0 = free; every 1 = 1, 2 = 1/2, 3 = 1/4, 4 = 1/8, 5 = 2, 6 = 4 beats
    o["burst"] = (sparkleSettings.beat & SPARKLE_BURST) != 0;
    o["through"] = (sparkleSettings.beat & SPARKLE_THROUGH) != 0;  // each twinkle runs through the palette
    o["colour"] = sparkleSettings.colour;  // 0 = white, 1 = the playing preset's palette, 2 + k = palette k
    o["step"] = sparkleSettings.colourStep;  // 0 = random colours, else along the palette by this much
    o["time"] = sparkleSettings.life;  // s a twinkle lasts (bursts: until the next tick)
}
static void sparkleFromJson(JsonObject d) {
    SparkleSettings& s = sparkleSettings;
    if (d["amount"].is<float>()) s.amount = constrain(d["amount"].as<float>(), 0.f, 1.f);
    if (d["beat"].is<int>()) s.beat = (s.beat & ~SPARKLE_GRID) | constrain(d["beat"].as<int>(), 0, 6);
    if (d["burst"].is<bool>()) s.beat = (s.beat & ~SPARKLE_BURST) | (d["burst"].as<bool>() ? SPARKLE_BURST : 0);
    if (d["through"].is<bool>()) s.beat = (s.beat & ~SPARKLE_THROUGH) | (d["through"].as<bool>() ? SPARKLE_THROUGH : 0);
    if (d["colour"].is<int>()) s.colour = constrain(d["colour"].as<int>(), 0, 1 + paletteCount);
    if (d["step"].is<float>()) s.colourStep = constrain(d["step"].as<float>(), 0.f, 1.f);
    if (d["time"].is<float>()) s.life = constrain(d["time"].as<float>(), 0.2f, 5.f);
}

// Preset i whole, from b (what plays, or a copy of it)
static void presetJson(JsonObject o, int i, const PresetBody& b) {
    const Preset& p = b.p;
    o["name"] = String(p.name);  // copied: a const char array is kept by pointer (ArduinoJson 7)
    if (presetOriginOf(i)) o["factory"] = presetOriginOf(i) - 1;  // factory preset k (else the user's own)
    o["changed"] = presetChanged(i);  // unsaved edits
    o["auto"] = presetInAuto(i);       // in Auto
    if (presetFresh(i)) o["fresh"] = true;  // just added: Save keeps a new name in place
    if (strcmp(p.name, presetSavedName(i)) != 0 && !presetFresh(i))
        o["savedName"] = presetSavedName(i);  // renamed: Save makes a new preset
    o["timing"] = b.sync.timing;
    o["beatsExp"] = b.sync.beatsExp;
    o["reverse"] = b.sync.reverse != 0;
    o["pulse"] = b.sync.pulse;
    o["character"] = b.sync.unusedSparkleColour & 0x80 ? b.sync.unusedSparkleColour & 0x1F : 0;  // what the music may pick it for (CHAR_* bits); 0: never
    o["follow"] = p.unusedSparkle < 0 ? constrain(-p.unusedSparkle - 1.f, 0.f, 3.f) : 1.f;  // how far the music may move its sliders, 0..3
    o["effect"] = p.effect;
    o["palette"] = p.palette;
    o["mirror"] = (p.mirror & 1) != 0;   // Mirror Y
    o["mirrorX"] = (p.mirror & 2) != 0;
    JsonArray a = o["params"].to<JsonArray>();
    for (int j = 0; j < EFFECTS[p.effect].n; j++) a.add(p.p[j]);
    JsonArray st = o["steps"].to<JsonArray>();  // the step pattern: per lane, bit s = step s
    for (uint32_t l : b.steps.lane) st.add(l);
    JsonArray ms = o["motions"].to<JsonArray>();
    for (const Motion& mo : b.motion) {
        JsonObject m = ms.add<JsonObject>();
        m["target"] = mo.target;
        m["shape"] = mo.shape;
        if (mo.inBeats == 2) {  // by the music: the options its shape byte holds
            m["toggle"] = signalMapToggle(mo.shape);
            m["filter"] = signalMapFilter(mo.shape);
            m["curve"] = signalMapCurve(mo.shape);
        }
        m["inBeats"] = mo.inBeats == 1;
        m["music"] = mo.inBeats == 2 ? (int)mo.beatsExp : -1;  // by the music: its source, else -1
        m["beatsExp"] = mo.beatsExp;
        m["from"] = mo.from;
        m["to"] = mo.to;
        m["seconds"] = mo.seconds;
        m["phase"] = mo.phase;
    }
    // What the music does to each slider (slider_map.h): source (255 off, 254 Auto), the source Auto
    // uses, Event's steps, the source range 0..255, the target range (its own when set, else the role's)
    JsonArray mp = o["maps"].to<JsonArray>();
    {
        for (int j = 0; j < EFFECTS[p.effect].n; j++) {
            const SliderMap& sm = b.maps.m[j];
            const ParamDef& pd = EFFECTS[p.effect].params[j];
            const uint8_t role = musicSliderRole(p.effect, j);
            float f, t;
            sliderMapRange(sm, role, p.p[j], pd.min, pd.max, f, t);
            JsonObject x = mp.add<JsonObject>();
            x["source"] = sm.source;
            x["auto"] = sliderMapSource(sliderMapDefault(), role);
            x["steps"] = sliderMapSteps(sm, role);
            x["lo"] = sm.lo;
            x["hi"] = sm.hi;
            x["from"] = f;
            x["to"] = t;
            x["set"] = (sm.steps & SM_RANGE_SET) != 0;
        }
    }
}
static void presetJson(JsonObject o, int i) { presetJson(o, i, presetBody(i)); }

// The list's view of preset i, without fetching it: name, effect, marks (the page fetches the one
// that plays whole, /api/preset?index=i)
static void presetSummaryJson(JsonObject o, int i) {
    o["name"] = String(presetName(i));
    if (presetOriginOf(i)) o["factory"] = presetOriginOf(i) - 1;
    o["effect"] = presetEffectOf(i);
    o["changed"] = presetChanged(i);
    o["auto"] = presetInAuto(i);
}

static void paletteJson(JsonObject o, const Palette& p) {
    o["name"] = String(p.name);  // copied: a const char array is kept by pointer (ArduinoJson 7)
    JsonArray a = o["colors"].to<JsonArray>();
    for (int j = 0; j < p.n; j++) a.add(hexColour(p.c[j]));
    JsonArray s = o["stops"].to<JsonArray>();  // where each colour sits, 0..1
    for (int j = 0; j < p.n; j++) s.add(roundf(p.pos[j] * 1000) / 1000);
    o["vibe"] = paletteVibes[&p - palettes];  // the vibes it fits: bit k for the k-th on the mood ring
    if (paletteOrigin[&p - palettes]) o["factory"] = paletteOrigin[&p - palettes] - 1;  // factory palette k
    JsonArray m = o["mids"].to<JsonArray>();  // where each blend is half-way, 0..1 of its stretch
    for (int j = 0; j < p.n - 1; j++) m.add(roundf((p.mid[j] ? p.mid[j] : 128) / 256.f * 1000) / 1000);
}

// A midpoint from 0..1 (of its stretch) to 256ths, kept within 5..251
static uint8_t midFrom(float v) {
    return (uint8_t)constrain((int)lroundf((isfinite(v) ? v : 0.5f) * 256.f), 5, 251);
}

static void statusJson(JsonObject o) {
    o["on"] = engineOn();
    o["current"] = engineCurrent();
    o["presetCount"] = presetCount;
    o["brightness"] = settings.brightness;
    o["rev"] = revision;
    o["autoLeft"] = roundf(engineAutoLeft() * 10) / 10;  // Auto: until the next change (s or bars), -1 = not running
    o["tempC"] = roundf(temperatureRead() * 10) / 10;  // the chip's own sensor: uncalibrated, may not work at all
    o["uptime"] = (uint32_t)(esp_timer_get_time() / 1000000);  // seconds since start
    o["resetReason"] = resetReasonText();
    JsonArray changed = o["changed"].to<JsonArray>();  // the presets with unsaved edits
    for (int i = 0; i < presetCount; i++)
        if (presetChanged(i)) changed.add(i);
    o["button"] = digitalRead(cfg::BUTTON_PIN) == LOW;  // held down now (to check the wiring)
    // The playing preset's motions: phase now and cycles per second, so the page can animate them
    JsonArray mo = o["motion"].to<JsonArray>();
    for (int m = 0; m < MOTIONS; m++) {
        float ph, rate;
        uint32_t cycle;
        engineMotion(m, ph, rate, cycle);
        JsonArray a = mo.add<JsonArray>();
        a.add(ph);
        a.add(rate);
        a.add(cycle);
        uint8_t raw[SignalTrace::MAX], out[SignalTrace::MAX];  // a music Animation: its last second, to play back
        const int n = engineMotionTrace(m, raw, out);
        if (n) {
            JsonArray r = a.add<JsonArray>(), q = a.add<JsonArray>();
            for (int k = 0; k < n; k++) r.add(raw[k]), q.add(out[k]);
        }
    }
    o["fps"] = roundf(engineFps() * 10) / 10;
    o["renderMs"] = roundf(engineRenderMs() * 10) / 10;
    o["sendMs"] = roundf(engineSendMs() * 10) / 10;
    {
        float avg, mx;
        oscPushTiming(avg, mx);
        o["pushMs"] = roundf(avg * 10) / 10;     // listeners' change check, smoothed
        o["pushMaxMs"] = roundf(mx * 10) / 10;   // longest since the last read
    }
    {
        uint32_t sent, failed, skipped;
        int err;
        engineArtNetStats(sent, failed, err, skipped);
        JsonObject a = o["artnet"].to<JsonObject>();
        a["sent"] = sent;      // packets
        a["failed"] = failed;  // packets sendto refused
        a["errno"] = err;      // why the last one failed
        a["skipped"] = skipped;  // frames: target out of reach
        uint32_t dropped, waitMax, sendMax;
        engineArtNetTiming(dropped, waitMax, sendMax);
        a["dropped"] = dropped;  // frames: the last one was still going out
        a["waitMaxMs"] = roundf(waitMax / 100.f) / 10;  // since the last /api/state
        a["sendMaxMs"] = roundf(sendMax / 100.f) / 10;
    }
    o["net"] = netModeText();
    o["wifi"] = netWifiText();
    o["heap"] = ESP.getFreeHeap();
    // How close memory has come to running out: the least free since start, and the biggest
    // single free block now (a request bigger than that fails even with more free in all)
    o["heapMin"] = esp_get_minimum_free_heap_size();
    o["heapBlock"] = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    routeHeapJson(o["routeHeap"].to<JsonObject>());
    o["configMode"] = netConfigMode();
    const BeatTime& b = engineBeat();
    JsonObject l = o["link"].to<JsonObject>();
    l["enabled"] = linkSettings.enabled != 0;
    l["bpm"] = round(b.bpm * 10) / 10;
    l["peers"] = b.peers;
    o["osc"] = oscStatusText();
    JsonObject m = o["music"].to<JsonObject>();
    m["enabled"] = musicSettings.enabled != 0;
    m["universe"] = musicSettings.universe;
    m["address"] = musicSettings.address;
    m["fresh"] = musicFresh();
    m["following"] = musicClockActive();
    m["packets"] = musicPackets();
    m["depth"] = musicSettings.depth;
    m["pick"] = musicSettings.pick != 0;
    m["keepOn"] = musicSettings.ignoreRoles != 0;
    {   // the brightness's map, and its last second for the page
        sliderMapJson(m["levelMap"].to<JsonObject>(), musicSettings.level, SM_ROLE_LEVEL, settings.brightness, 0, 255);
        uint8_t raw[SignalTrace::MAX], out[SignalTrace::MAX];
        sliderTraceJson(m, "levelTrace", raw, out, musicLevelTrace(raw, out));
    }
    m["accents"] = musicSettings.accents;
    m["hits"] = musicSettings.hits != 0;
    m["picking"] = musicPicking();
    m["intensity"] = roundf(musicIntensity() * 100) / 100;
    {
        static const char* const SECTIONS[] = {"none", "breakdown", "bass break", "groove", "full"};
        const uint8_t sec = musicBlock()[10] & 7;
        m["section"] = musicAnalysed() && sec <= 4 ? SECTIONS[sec] : "";
        m["events"] = musicBlock()[14];
    }
    // The sliders the music moves, as they are now (null: as the preset has them), for the page
    {
        int de;
        float dv[MAXP];
        const uint32_t mask = musicDriven(de, dv);
        if (mask && de >= 0 && de < NUM_EFFECTS) {
            m["effect"] = de;
            m["roles"] = effectsRoles(de);
            JsonArray dr = m["drive"].to<JsonArray>();
            for (int j = 0; j < EFFECTS[de].n; j++) {
                if (mask >> j & 1) dr.add(roundf(dv[j] * 1000) / 1000);
                else dr.add(nullptr);
            }
            float sg[MAXP];  // each map's signal now (0..1): the dot on the slider
            musicDrivenSignals(sg);
            JsonArray sa = m["sig"].to<JsonArray>();
            for (int j = 0; j < EFFECTS[de].n; j++) {
                if (mask >> j & 1) sa.add(roundf(sg[j] * 1000) / 1000);
                else sa.add(nullptr);
            }
        }
    }
    m["text"] = musicStatusText() +
                (musicCharacter() && musicPickedFrom() >= 0 ? " (" + String(musicPickedFrom()) + " presets)" : "") +
                (musicFresh() ? " · LEDs: " + String(musicRoleName(musicRole(MUSIC_GROUP_LED))) : "");
    m["role"] = musicRoleName(musicRole(MUSIC_GROUP_LED));
    m["charBits"] = musicCharacter();  // what the music asks for now (CHAR_* bits)
            {   // each map's last second, 20 a second: the signal and the slider (0..255 of its range), to play back
                JsonArray ta = m["trace"].to<JsonArray>();
                for (int j = 0; j < MAXP; j++) {
                    uint8_t raw[SignalTrace::MAX], out[SignalTrace::MAX];
                    const int n = musicMapTrace(j, raw, out);
                    if (!n) { ta.add(nullptr); continue; }
                    JsonArray a = ta.add<JsonArray>();
                    JsonArray r = a.add<JsonArray>(), q = a.add<JsonArray>();
                    for (int k = 0; k < n; k++) r.add(raw[k]), q.add(out[k]);
                }
            }
    m["vibe"] = musicVibe();  // the mood ring's position (-1: none)
    m["vibeName"] = musicVibeName(musicVibe());
    m["palette"] = musicPlayingPalette;
    JsonArray mb = m["block"].to<JsonArray>();
    for (int k = 0; k < MUSIC_CHANNELS; k++) mb.add(musicBlock()[k]);
}

String webStatusJson() {
    JsonDocument d;
    statusJson(d.to<JsonObject>());
    String s;
    serializeJson(d, s);
    return s;
}

static const char BUILD[] = __DATE__ " " __TIME__;

// The firmware's own fingerprint (its ELF's SHA-256, first 16 hex digits): differs with every
// build, so an open page knows to fetch the new firmware's page
static const char* firmwareId() {
    static char id[17] = "";
    if (!id[0]) esp_ota_get_app_elf_sha256(id, sizeof(id));
    return id;
}

// A fingerprint of the effect table (names, sliders, ranges, help): the page caches /api/effects
// under it. BUILD alone isn't enough: it only changes when this file is compiled.
static uint32_t effectsVersion() {
    static uint32_t h = 0;
    if (h) return h;
    h = 2166136261u;
    auto add = [](const void* p, size_t n) {
        for (size_t k = 0; k < n; k++) h = (h ^ ((const uint8_t*)p)[k]) * 16777619u;
    };
    auto str = [&](const char* s) { if (s) add(s, strlen(s) + 1); else add("", 1); };
    for (int i = 0; i < NUM_EFFECTS; i++) {
        const EffectDef& e = EFFECTS[i];
        str(e.name); str(e.cycle); str(e.help); str(effectsRoles(i));
        add(&e.n, 1); add(&e.speedParam, 1); add(&e.ownSparkle, 1);
        for (int j = 0; j < e.n; j++) {
            const ParamDef& p = e.params[j];
            str(p.name); str(p.help);
            add(&p.min, 4); add(&p.max, 4); add(&p.def, 4); add(&p.step, 4);
        }
    }
    if (!h) h = 1;
    return h;
}

// The effects, one at a time after an empty list (~25 KB as one document)
static void effectsTail(ChunkOut& out) {
    for (int i = 0; i < NUM_EFFECTS; i++) {
        JsonDocument d;
        JsonObject o = d.to<JsonObject>();
        o["name"] = EFFECTS[i].name;
        o["sparkle"] = !EFFECTS[i].ownSparkle;
        if (EFFECTS[i].cycle) o["cycle"] = EFFECTS[i].cycle;
        o["speedParam"] = EFFECTS[i].speedParam;
        if (EFFECTS[i].steps) o["steps"] = true;  // plays the preset's step pattern
        o["help"] = EFFECTS[i].help;
        const char* roles = effectsRoles(i);   // what the music does to each slider (a letter each)
        JsonArray ps = o["params"].to<JsonArray>();
        for (int j = 0; j < EFFECTS[i].n; j++) {
            const ParamDef& pd = EFFECTS[i].params[j];
            JsonObject q = ps.add<JsonObject>();
            q["name"] = pd.name;
            q["help"] = pd.help;
            q["min"] = pd.min;
            q["max"] = pd.max;
            q["step"] = pd.step;
            q["def"] = pd.def;
            const char r[2] = {j < (int)strlen(roles) ? roles[j] : '.', 0};
            q["role"] = String(r);  // copied: r is reused for the next slider
        }
        if (i) out.write(',');
        serializeJson(d, out);
    }
}

static void handleEffects() {
    JsonDocument d;
    d.to<JsonArray>();
    sendJson(d);
    replyTail = effectsTail;
    replyCache = true;
}

// ,"palettes":[...],"presets":[...] written item by item (each under the engine lock, briefly).
// whole: every preset whole (the presets file), else only the playing one (the page's state)
static void listsOut(ChunkOut& out, bool whole) {
    out.print(",\"palettes\":[");
    for (int k = 0;; k++) {
        JsonDocument e;
        {
            EngineLock lock;
            if (k >= paletteCount) break;
            paletteJson(e.to<JsonObject>(), palettes[k]);
        }
        if (k) out.write(',');
        serializeJson(e, out);
    }
    out.print("],\"presets\":[");
    for (int i = 0;; i++) {
        JsonDocument e;
        {
            EngineLock lock;
            if (i >= presetCount) break;
            if (whole) {
                PresetBody* b = (PresetBody*)malloc(sizeof(PresetBody));  // (not cached: the list would push out the others)
                if (b) presetPeek(i, *b), presetJson(e.to<JsonObject>(), i, *b), free(b);
            } else if (i == engineCurrent()) {
                presetJson(e.to<JsonObject>(), i);
            } else {
                presetSummaryJson(e.to<JsonObject>(), i);
            }
        }
        if (i) out.write(',');
        serializeJson(e, out);
    }
    out.write(']');
}
static void listsTail(ChunkOut& out) { listsOut(out, false); }
static void listsTailWhole(ChunkOut& out) { listsOut(out, true); }

static void handleState() {
    JsonDocument d;
    statusJson(d.to<JsonObject>());
    d["brightness"] = settings.brightness;
    d["effectBrightness"] = levels.effect;    // 0..255, under the master brightness
    d["sparkleBrightness"] = levels.sparkle;  // 0..255
    d["paletteLock"] = paletteLock;  // -1 = each preset's own palette, else that palette (not saved)
    d["gamma"] = settings.gamma;
    d["target"] = IPAddress(settings.target).toString();
    JsonObject lay = d["layout"].to<JsonObject>();
    lay["nx"] = layout.nx;
    lay["ny"] = layout.ny;
    lay["length"] = layout.length;
    lay["aspect"] = layout.aspect;
    lay["measured"] = layout.measured != 0;
    JsonArray ru = lay["rowUni"].to<JsonArray>();
    for (int b = 0; b < layout.ny; b++) ru.add(layout.rowUni[b]);
    JsonArray ro = lay["rowOrder"].to<JsonArray>();  // colour order per row, 0 RGB .. 5 BGR
    for (int b = 0; b < layout.ny; b++) ro.add(rowOrder[b]);
    lay["maxLeds"] = MAX_LEDS;
    // Each row's place across the layout in metres, as the effects use it (for the preview)
    {
        JsonArray ry = lay["rowY"].to<JsonArray>();
        const bool measured = layout.measured && layout.ny == cfg::CEILING_ROWS;
        const float spacing = layout.aspect * layout.length / max(1, (int)layout.nx);
        for (int b = 0; b < layout.ny; b++) ry.add(roundf((measured ? cfg::CEILING_Y[b] : b * spacing) * 1000) / 1000);
    }
    lay["measuredRows"] = cfg::CEILING_ROWS;
    d["build"] = BUILD;
    d["firmware"] = firmwareId();
    d["effectsVersion"] = effectsVersion();  // the page gets /api/effects?v=<this>, cached
    d["maxPresets"] = MAX_PRESETS;
    JsonObject au = d["auto"].to<JsonObject>();
    au["enabled"] = autoSettings.enabled != 0;
    au["inBars"] = autoSettings.inBars != 0;
    au["barsExp"] = autoSettings.barsExp;
    au["seconds"] = autoSettings.seconds;
    au["shuffle"] = autoSettings.shuffle != 0;
    au["fade"] = switchFadeBeats;
    sparkleJson(d["sparkle"].to<JsonObject>());
    d["maxPalettes"] = MAX_PALETTES;
    d["linkLatency"] = linkSettings.latencyMs;
    sendJson(d);
    replyTail = listsTail;  // "palettes" and "presets", one at a time
}

static void handleStatus() {
    JsonDocument d;
    statusJson(d.to<JsonObject>());
    sendJson(d);
}

static void handleSet() {
    JsonDocument d;
    if (!readBody(d)) return;
    // The palette lock alone: live only, never saved (so nothing is marked for saving)
    if (d["paletteLock"].is<int>()) {
        paletteLock = constrain(d["paletteLock"].as<int>(), -1, paletteCount - 1);
        webChanged();
        if (d.size() == 1) { handleStatus(); return; }
    }
    if (d["brightness"].is<int>()) settings.brightness = constrain(d["brightness"].as<int>(), 0, 255);
    if (d["effectBrightness"].is<int>()) levels.effect = constrain(d["effectBrightness"].as<int>(), 0, 255);
    if (d["sparkleBrightness"].is<int>()) levels.sparkle = constrain(d["sparkleBrightness"].as<int>(), 0, 255);
    if (d["gamma"].is<float>()) {
        settings.gamma = constrain(d["gamma"].as<float>(), 1.f, 3.f);
        webChanged();
    }
    if (d["target"].is<const char*>()) {
        IPAddress ip;
        if (ip.fromString(d["target"].as<const char*>())) settings.target = (uint32_t)ip;
        webChanged();
    }
    if (d["current"].is<int>()) engineSelect(d["current"].as<int>());
    if (d["on"].is<bool>()) engineSetOn(d["on"].as<bool>());
    storeMarkDirty();
    handleStatus();
}

static void handlePreset() {
    JsonDocument d;
    if (!readBody(d)) return;
    const int i = d["index"] | -1;
    if (i < 0 || i >= presetCount) { reply(400, "text/plain", "bad index"); return; }
    Preset& p = presets[i];
    // {"motion": m, ...fields}: one motion's settings, and nothing else. Its fields share names
    // with the preset's own (beatsExp: a motion's period in beats, or the preset's beats per cycle),
    // so they are never read as the preset's.
    if (d["motion"].is<int>()) {
        const int m = d["motion"].as<int>();
        if (m < 0 || m >= MOTIONS) { reply(400, "text/plain", "bad motion"); return; }
        Motion& mo = presetMotion[i][m];
        const EffectDef& e = EFFECTS[p.effect];
        if (d["target"].is<int>()) mo.target = constrain(d["target"].as<int>(), 0, (int)e.n);
        if (d["shape"].is<int>() && mo.inBeats != 2) mo.shape = constrain(d["shape"].as<int>(), 0, NUM_SHAPES - 1);
        if (d["inBeats"].is<bool>()) {
            if (mo.inBeats == 2) mo.shape = SHAPE_SINE;
            mo.inBeats = d["inBeats"].as<bool>() ? 1 : 0;
        }
        if (d["music"].is<int>()) {  // by the music: a source 0..MUSIC_SOURCES-1, or -1 for not
            const int src = d["music"].as<int>();
            if (src >= 0 && src < MUSIC_SOURCES) {
                if (mo.inBeats != 2) mo.shape = signalMapPack(false, 0, 0);  // straight, no filter or toggle
                mo.inBeats = 2, mo.beatsExp = src;
            } else if (mo.inBeats == 2) mo.inBeats = 0, mo.beatsExp = 3, mo.shape = SHAPE_SINE;
        }
        if (mo.inBeats == 2 && (d["toggle"].is<bool>() || d["filter"].is<int>() || d["curve"].is<int>()))
            mo.shape = signalMapPack(d["toggle"] | signalMapToggle(mo.shape), d["filter"] | signalMapFilter(mo.shape),
                                    d["curve"] | signalMapCurve(mo.shape));
        if (d["beatsExp"].is<int>()) mo.beatsExp = constrain(d["beatsExp"].as<int>(), 0, 6);
        if (d["seconds"].is<float>()) mo.seconds = constrain(d["seconds"].as<float>(), mo.inBeats == 2 ? 0.f : 0.25f, 600.f);  // music: the high mark
        if (d["phase"].is<float>()) mo.phase = constrain(d["phase"].as<float>(), 0.f, 1.f);
        if (d["from"].is<float>()) mo.from = d["from"].as<float>();
        if (d["to"].is<float>()) mo.to = d["to"].as<float>();
        if (mo.target) {  // the ends within the slider's range
            const ParamDef& pd = e.params[mo.target - 1];
            mo.from = constrain(mo.from, pd.min, pd.max);
            mo.to = constrain(mo.to, pd.min, pd.max);
        }
        JsonDocument r;
        presetJson(r.to<JsonObject>(), i);
        sendJson(r);
        return;
    }
    // {"map": j, ...}: slider j's map: source (0.. a music source, 254 Auto, 255 off), steps, lo, hi
    // (0..255), from and to (the target range; sets it), reset (back to the role's range)
    if (d["map"].is<int>()) {
        const int j = d["map"].as<int>();
        if (!presetMaps || j < 0 || j >= EFFECTS[p.effect].n) { reply(400, "text/plain", "bad map"); return; }
        SliderMap& sm = presetMaps[i].m[j];
        if (d["source"].is<int>()) {
            const int v = d["source"].as<int>();
            if (v == SM_AUTO || v == SM_OFF || (v >= 0 && v < MUSIC_SOURCES)) sm.source = (uint8_t)v;
        }
        if (d["steps"].is<int>()) sm.steps = (sm.steps & SM_RANGE_SET) | (d["steps"].as<int>() & (SM_STEPS | SM_IN_TURN));
        if (d["lo"].is<int>()) sm.lo = constrain(d["lo"].as<int>(), 0, 255);
        if (d["hi"].is<int>()) sm.hi = constrain(d["hi"].as<int>(), 0, 255);
        if (d["from"].is<float>() && d["to"].is<float>()) {
            sm.from = d["from"].as<float>();
            sm.to = d["to"].as<float>();
            sm.steps |= SM_RANGE_SET;
        }
        if (d["reset"] | false) sm.steps &= ~SM_RANGE_SET;
        JsonDocument r;
        presetJson(r.to<JsonObject>(), i);
        sendJson(r);
        return;
    }
    if (d["name"].is<const char*>()) {
        presetRename(i, d["name"].as<const char*>());  // an edit: Save makes it a new preset
        webChanged();
    }
    // Save: what plays becomes the preset. Revert: back to the saved version.
    int savedAs = -1;  // Save with a new name: the new preset's index
    if (d["save"] | false) {
        const int k = presetSave(i);
        if (k >= 0 && k != i) {
            savedAs = k;
            webChanged();
            if (i == settings.current) engineResetEffect();  // it went back to what was saved
            engineSelect(k);                                  // the edits play on, as the new preset
        }
    }
    if (d["revert"] | false) {
        const uint8_t was = p.effect;
        presetRevert(i);
        webChanged();
        if (i == settings.current && p.effect != was) engineResetEffect();
    }
    if (d["effect"].is<int>()) {
        const int e = d["effect"].as<int>();
        if (e >= 0 && e < NUM_EFFECTS && e != p.effect) {
            presetChangeEffect(i, e);  // its motions go off: their sliders are gone
            webChanged();
            if (i == settings.current) engineResetEffect();
        }
    }
    if (d["palette"].is<int>()) p.palette = constrain(d["palette"].as<int>(), 0, paletteCount - 1);
    if (d["mirror"].is<bool>()) p.mirror = (p.mirror & ~1) | (d["mirror"].as<bool>() ? 1 : 0);
    if (d["mirrorX"].is<bool>()) p.mirror = (p.mirror & ~2) | (d["mirrorX"].as<bool>() ? 2 : 0);
    if (d["params"].is<JsonArray>()) {
        JsonArray a = d["params"].as<JsonArray>();
        const EffectDef& e = EFFECTS[p.effect];
        for (int j = 0; j < e.n && j < (int)a.size(); j++)
            p.p[j] = constrain(a[j].as<float>(), e.params[j].min, e.params[j].max);
    }
    if (d["steps"].is<JsonArray>()) {
        JsonArray a = d["steps"].as<JsonArray>();
        for (int k = 0; k < SEQ_LANES && k < (int)a.size(); k++) presetSteps[i].lane[k] = a[k].as<uint32_t>();
    }
    if (d["timing"].is<int>()) presetSync[i].timing = constrain(d["timing"].as<int>(), 0, (int)TIMING_BEATS);
    if (d["beatsExp"].is<int>()) presetSync[i].beatsExp = constrain(d["beatsExp"].as<int>(), 0, 6);
    if (d["reverse"].is<bool>()) presetSync[i].reverse = d["reverse"].as<bool>();
    if (d["pulse"].is<float>()) presetSync[i].pulse = constrain(d["pulse"].as<float>(), 0.f, 1.f);
    if (d["character"].is<int>()) presetSetCharacter(i, (uint8_t)d["character"].as<int>());
    if (d["follow"].is<float>()) presetSetFollow(i, d["follow"].as<float>());
    if (d["auto"].is<bool>()) {  // in Auto or not: a setting, saved at once (not a preset edit)
        presetSetInAuto(i, d["auto"].as<bool>());
    }
    // Edits play at once and stay unsaved until Save: nothing to write to flash here
    JsonDocument r;
    presetJson(r.to<JsonObject>(), savedAs >= 0 ? savedAs : i);
    if (savedAs >= 0) r["savedAs"] = savedAs;
    sendJson(r);
}

// GET ?index=i: preset i whole (the page has the others as names until one plays)
static void handlePresetGet() {
    const int i = hasArg("index") ? arg("index").toInt() : -1;
    if (i < 0 || i >= presetCount) { reply(400, "text/plain", "bad index"); return; }
    JsonDocument r;
    presetJson(r.to<JsonObject>(), i);
    sendJson(r);
}

// The preset list: {"add": from} copies preset `from` to the end (and plays it),
// {"delete": i}, {"move": i, "to": j}. Answers with the whole state.
static void handlePresetList() {
    JsonDocument d;
    if (!readBody(d)) return;
    bool ok = false;
    if (d["add"].is<int>()) {
        const int i = presetAdd(d["add"].as<int>());
        ok = i >= 0;
        if (ok) engineSelect(i);
    } else if (d["delete"].is<int>()) {
        ok = engineDeletePreset(d["delete"].as<int>());
    } else if (d["move"].is<int>() && d["to"].is<int>()) {
        ok = engineMovePreset(d["move"].as<int>(), d["to"].as<int>());
    }
    if (!ok) { reply(400, "text/plain", "not possible"); return; }
    webChanged();
    handleState();
}

// The palette list: {"add": from} copies palette rom to the end, {"delete": k}. Answers with the
// whole state.
static int paletteAddFactory();  // below, with the factory settings

static void handlePaletteList() {
    JsonDocument d;
    if (!readBody(d)) return;
    bool ok = false;
    if (d["add"].is<int>()) ok = paletteAdd(d["add"].as<int>()) >= 0;
    else if (d["delete"].is<int>()) ok = paletteDelete(d["delete"].as<int>());
    else if (d["factory"].as<bool>()) ok = paletteAddFactory() > 0;  // the factory palettes the list lacks
    if (!ok) { reply(400, "text/plain", "not possible"); return; }
    webChanged();
    handleState();
}

static void handlePalette() {
    JsonDocument d;
    if (!readBody(d)) return;
    const int i = d["index"] | -1;
    if (i < 0 || i >= paletteCount) { reply(400, "text/plain", "bad index"); return; }
    Palette& p = palettes[i];
    if (d["name"].is<const char*>()) {
        strlcpy(p.name, d["name"].as<const char*>(), sizeof(p.name));
        webChanged();
    }
    if (d["vibe"].is<int>()) {  // its vibes
        paletteVibes[i] = (uint16_t)(d["vibe"].as<int>() & MUSIC_VIBE_ALL);
        storeMarkDirty();
    }
    if (d["colors"].is<JsonArray>()) {
        JsonArray a = d["colors"].as<JsonArray>();
        if (a.size() >= 2) {
            if (p.n != min((int)a.size(), PAL_MAX)) webChanged();
            p.n = min((int)a.size(), PAL_MAX);
            for (int j = 0; j < p.n; j++) p.c[j] = parseColour(a[j].as<const char*>());
            paletteEvenStops(p);  // unless stops come with them
        }
    }
    // stops: where each colour sits along the palette, 0..1 (kept in order)
    if (d["stops"].is<JsonArray>()) {
        JsonArray s = d["stops"].as<JsonArray>();
        for (int j = 0; j < p.n && j < (int)s.size(); j++) p.pos[j] = s[j].as<float>();
        paletteSanitizeStops(p);
    }
    // mids: where each blend is half-way, 0..1 of its stretch (0.5 = straight)
    if (d["mids"].is<JsonArray>()) {
        JsonArray m = d["mids"].as<JsonArray>();
        for (int j = 0; j < PAL_MAX; j++) p.mid[j] = j < p.n - 1 && j < (int)m.size() ? midFrom(m[j].as<float>()) : 128;
    } else if (d["colors"].is<JsonArray>()) {
        for (uint8_t& v : p.mid) v = 128;  // colours without midpoints: straight blends
    }
    storeMarkDirty();
    JsonDocument r;
    paletteJson(r.to<JsonObject>(), p);
    sendJson(r);
}

// Takes effect at once; presets and palettes are kept
static void handleLayout() {
    JsonDocument d;
    if (!readBody(d)) return;
    Layout l = layout;
    if (d["nx"].is<int>()) l.nx = constrain(d["nx"].as<int>(), 1, MAX_X);
    if (d["ny"].is<int>()) l.ny = constrain(d["ny"].as<int>(), 1, MAX_Y);
    if (d["length"].is<float>()) l.length = d["length"].as<float>();
    if (d["aspect"].is<float>()) l.aspect = d["aspect"].as<float>();
    if (d["measured"].is<bool>()) l.measured = d["measured"].as<bool>();
    // rowUni: start universe per row; rows not listed continue after the last one listed
    if (d["rowUni"].is<JsonArray>()) {
        JsonArray a = d["rowUni"].as<JsonArray>();
        const int n = min((int)a.size(), MAX_Y);
        for (int b = 0; b < n; b++) l.rowUni[b] = constrain(a[b].as<int>(), 0, 32767);
        layoutFillUniverses(l, n, n ? l.rowUni[0] : 0);
    }
    if (l.nx * l.ny > MAX_LEDS) {
        reply(400, "text/plain", "at most " + String(MAX_LEDS) + " LEDs");
        return;
    }
    // Another LED count: saved, then a restart, so every buffer is set up afresh at its size (resizing
    // them while running left the memory in pieces). Length, spacing, universes, colour order: live.
    const bool resize = l.nx != layout.nx || l.ny != layout.ny;
    layout = l;
    // rowOrder: colour order per row (0 RGB, 1 RBG, 2 GRB, 3 GBR, 4 BRG, 5 BGR)
    if (d["rowOrder"].is<JsonArray>()) {
        JsonArray a = d["rowOrder"].as<JsonArray>();
        for (int b = 0; b < (int)a.size() && b < MAX_Y; b++) rowOrder[b] = constrain(a[b].as<int>(), 0, NUM_ORDERS - 1);
    }
    engineLayoutChanged();  // saves it
    if (resize) {
        storeSaveNow();  // and anything else waiting to be saved
        reply(200, "application/json", "{\"restarting\":true}");
        restartRequested = true;
        restartAt = millis();
        return;
    }
    webChanged();
    handleState();
}

// The Sparkle overlay (one for all presets): {amount, beat, burst, colour}
static void handleSparkle() {
    JsonDocument d;
    if (!readBody(d)) return;
    sparkleFromJson(d.as<JsonObject>());
    storeMarkDirty();
    webChanged();
    handleStatus();
}

// Auto: {enabled, inBars, barsExp, seconds, shuffle}
static void handleAuto() {
    JsonDocument d;
    if (!readBody(d)) return;
    AutoSettings& a = autoSettings;
    if (d["enabled"].is<bool>()) a.enabled = d["enabled"].as<bool>();
    if (d["inBars"].is<bool>()) a.inBars = d["inBars"].as<bool>();
    if (d["barsExp"].is<int>()) a.barsExp = constrain(d["barsExp"].as<int>(), -2, 6);
    if (d["seconds"].is<float>()) a.seconds = constrain(d["seconds"].as<float>(), 1.f, 3600.f);
    if (d["shuffle"].is<bool>()) a.shuffle = d["shuffle"].as<bool>();
    if (d["fade"].is<float>()) switchFadeBeats = constrain(d["fade"].as<float>(), 0.f, SWITCH_FADE_MAX);
    storeMarkDirty();
    webChanged();
    handleStatus();
}

// Ableton Link: enabled, tempo (with Link enabled it changes everyone's), output latency
static void handleLink() {
    JsonDocument d;
    if (!readBody(d)) return;
    if (d["enabled"].is<bool>()) linkSettings.enabled = d["enabled"].as<bool>();
    if (d["bpm"].is<float>()) engineSetTempo(d["bpm"].as<float>());
    if (d["latency"].is<float>()) {
        linkSettings.latencyMs = constrain(d["latency"].as<float>(), 0.f, 500.f);
        webChanged();
    }
    storeMarkDirty();
    handleStatus();
}

// Music in (the director's block over sACN): enabled, universe, start address
static void handleMusic() {
    JsonDocument d;
    if (!readBody(d)) return;
    if (d["enabled"].is<bool>()) musicSettings.enabled = d["enabled"].as<bool>() ? 1 : 0;
    if (d["universe"].is<int>()) musicSettings.universe = constrain(d["universe"].as<int>(), 1, 63999);
    if (d["address"].is<int>()) musicSettings.address = constrain(d["address"].as<int>(), 1, 512 - MUSIC_CHANNELS + 1);
    if (d["depth"].is<float>()) musicSettings.depth = constrain(d["depth"].as<float>(), 0.f, 3.f);
    if (d["pick"].is<bool>()) musicSettings.pick = d["pick"].as<bool>() ? 1 : 0;
    if (d["keepOn"].is<bool>()) musicSettings.ignoreRoles = d["keepOn"].as<bool>() ? 1 : 0;
    if (d["accents"].is<float>()) musicSettings.accents = constrain(d["accents"].as<float>(), 0.f, 1.f);
    if (d["hits"].is<bool>()) musicSettings.hits = d["hits"].as<bool>() ? 1 : 0;
    if (d["levelMap"].is<JsonObject>()) sliderMapEdit(musicSettings.level, d["levelMap"]);  // the brightness's map
    if (d["test"].is<const char*>()) {  // a hit now, to judge it: nothing to save
        musicTestHit(d["test"].as<const char*>());
        handleStatus();
        return;
    }
    musicSave();
    webChanged();
    handleStatus();
}

// An IP field: empty = 0.0.0.0. False (into unchanged) when it isn't an address.
static bool ipField(JsonVariant v, IPAddress& into) {
    String s = v.as<const char*>();
    s.trim();
    IPAddress ip;
    if (!s.length()) ip = IPAddress(0, 0, 0, 0);
    else if (!ip.fromString(s)) return false;
    into = ip;
    return true;
}
static String ipText(IPAddress ip) { return (uint32_t)ip ? ip.toString() : String(""); }
// A subnet mask: ones, then zeros (0.0.0.0 = automatic)
static bool maskOk(IPAddress m) {
    const uint32_t v = ((uint32_t)m[0] << 24) | ((uint32_t)m[1] << 16) | ((uint32_t)m[2] << 8) | m[3];
    return (~v & (~v + 1)) == 0;
}

static void handleNetGet() {
    JsonDocument d;
    d["name"] = netSettings.name;
    d["fallback"] = (uint32_t)netSettings.fallbackIp ? netSettings.fallbackIp.toString() : String("");
    d["autoFallback"] = netAutoFallbackIp().toString();
    d["fixed"] = netSettings.fixedIp;
    d["mask"] = ipText(netSettings.netmask);
    d["autoMask"] = netAutoNetmask().toString();
    d["gateway"] = ipText(netSettings.gateway);
    d["apPassSet"] = netSettings.apPass.length() > 0;
    sendJson(d);
}

// Network settings take effect after a restart. Empty password fields keep the saved password;
// "-" clears it.
static void handleNetSet() {
    JsonDocument d;
    if (!readBody(d)) return;
    if (d["name"].is<const char*>()) netSettings.name = d["name"].as<const char*>();
    if (d["fallback"].is<const char*>()) {
        IPAddress ip;
        String s = d["fallback"].as<const char*>();
        s.trim();
        if (!s.length()) netSettings.fallbackIp = IPAddress(0, 0, 0, 0);
        else if (ip.fromString(s)) netSettings.fallbackIp = ip;
        else { reply(400, "text/plain", "bad fallback IP"); return; }
    }
    if (d["fixed"].is<bool>()) netSettings.fixedIp = d["fixed"].as<bool>();
    if (d["mask"].is<const char*>()) {
        IPAddress m;
        if (!ipField(d["mask"], m) || !maskOk(m)) { reply(400, "text/plain", "bad subnet mask"); return; }
        netSettings.netmask = m;
    }
    if (d["gateway"].is<const char*>() && !ipField(d["gateway"], netSettings.gateway)) {
        reply(400, "text/plain", "bad gateway");
        return;
    }
    auto pass = [](JsonVariant v, String& into) {
        if (!v.is<const char*>()) return;
        String s = v.as<const char*>();
        if (s == "-") into = "";
        else if (s.length()) into = s;
    };
    pass(d["apPass"], netSettings.apPass);
    if (netSettings.apPass.length() && netSettings.apPass.length() < 8) {
        reply(400, "text/plain", "hotspot password needs 8 or more characters");
        return;
    }
    netSave();
    reply(200, "application/json", "{\"restarting\":true}");
    restartRequested = true;
    restartAt = millis();
}

// Settings file: the installation (output, Link, Music in, layout, network with the hotspot
// password) as one JSON document. The presets are a file of their own (/api/presetsfile).
static void backupDoc(JsonDocument& d) {
    d["beamled"] = 1;  // file format
    d["paramOrder"] = 4;  // 4: Centre X across; 3: X along; 2: lengths in metres; missing: the old order
    d["build"] = BUILD;
    JsonObject o = d["output"].to<JsonObject>();
    o["target"] = IPAddress(settings.target).toString();
    o["brightness"] = settings.brightness;
    o["gamma"] = settings.gamma;
    JsonObject l = d["link"].to<JsonObject>();
    l["enabled"] = linkSettings.enabled != 0;
    l["bpm"] = linkSettings.bpm;
    l["latency"] = linkSettings.latencyMs;
    JsonObject mu = d["music"].to<JsonObject>();
    mu["enabled"] = musicSettings.enabled != 0;
    mu["universe"] = musicSettings.universe;
    mu["address"] = musicSettings.address;
    mu["depth"] = musicSettings.depth;
    mu["pick"] = musicSettings.pick != 0;
    mu["keepOn"] = musicSettings.ignoreRoles != 0;
    mu["accents"] = musicSettings.accents;
    mu["hits"] = musicSettings.hits != 0;
    sliderMapJson(mu["levelMap"].to<JsonObject>(), musicSettings.level, SM_ROLE_LEVEL, settings.brightness, 0, 255);
    JsonObject y = d["layout"].to<JsonObject>();
    y["nx"] = layout.nx;
    y["ny"] = layout.ny;
    y["length"] = layout.length;
    y["aspect"] = layout.aspect;
    y["measured"] = layout.measured != 0;
    JsonArray ru = y["rowUni"].to<JsonArray>();
    for (int b = 0; b < layout.ny; b++) ru.add(layout.rowUni[b]);
    JsonArray ro = y["rowOrder"].to<JsonArray>();
    for (int b = 0; b < layout.ny; b++) ro.add(rowOrder[b]);
    JsonObject n = d["network"].to<JsonObject>();
    n["name"] = netSettings.name;
    n["fallback"] = (uint32_t)netSettings.fallbackIp ? netSettings.fallbackIp.toString() : String("");
    n["fixed"] = netSettings.fixedIp;
    n["mask"] = ipText(netSettings.netmask);
    n["gateway"] = ipText(netSettings.gateway);
    n["hotspotPassword"] = netSettings.apPass;
}
static void handleBackup() {
    JsonDocument d;
    backupDoc(d);
    sendJson(d);
}

// A settings file that doesn't fit: why, else empty
static String settingsCheck(JsonDocument& d) {
    if ((d["beamled"] | 0) != 1) return "not a beamLED settings file";
    if (d["layout"].is<JsonObject>()) {
        JsonObject y = d["layout"];
        const int nx = constrain(y["nx"] | (int)layout.nx, 1, MAX_X), ny = constrain(y["ny"] | (int)layout.ny, 1, MAX_Y);
        if (nx * ny > MAX_LEDS) return "at most " + String(MAX_LEDS) + " LEDs";
    }
    return "";
}

// A palette from a presets file (or the built-in lists) into p, its vibes into vibe
static void paletteFromJson(JsonObject q, Palette& p, uint16_t& vibe) {
    strlcpy(p.name, q["name"] | "Palette", sizeof(p.name));
    JsonArray cs = q["colors"].as<JsonArray>();
    p.n = constrain((int)cs.size(), 2, PAL_MAX);
    for (int j = 0; j < p.n; j++) p.c[j] = parseColour(j < (int)cs.size() ? cs[j].as<const char*>() : "#000000");
    paletteEvenStops(p);
    JsonArray st = q["stops"].as<JsonArray>();
    if ((int)st.size() == p.n) {
        for (int j = 0; j < p.n; j++) p.pos[j] = st[j].as<float>();
        paletteSanitizeStops(p);
    }
    // Its vibes; older files: a stretch of the mood ring [from, to], their colour schemes, or the name
    if (q["vibe"].is<int>())
        vibe = (uint16_t)(q["vibe"].as<int>() & MUSIC_VIBE_ALL);
    else if (q["vibe"].is<JsonArray>() && q["vibe"].size() == 2)
        vibe = musicVibeFromStretch((uint16_t)((q["vibe"][0].as<int>() & 255) | (q["vibe"][1].as<int>() & 255) << 8));
    else if (q["schemes"] | 0)
        vibe = musicVibeFromOld((uint16_t)(q["schemes"] | 0), 0);
    else
        vibe = musicVibeByName(p.name);
    JsonArray mi = q["mids"].as<JsonArray>();  // missing in backups from before midpoints
    for (int j = 0; j < PAL_MAX; j++) p.mid[j] = j < (int)mi.size() ? midFrom(mi[j].as<float>()) : 128;
}

// One preset from a presets file (or the built-in ones) into b. npal: the palettes it may use;
// oldOrder, metres, centres: the file's slider version (its paramOrder below 2, 3, 4)
static void presetFromJson(JsonObject q, PresetBody& b, int npal, bool oldOrder, bool metres, bool centres) {
    presetBodyDefault(b, q["name"] | "Preset");
    Preset& p = b.p;
    presetSetEffect(p, constrain(q["effect"] | 0, 0, NUM_EFFECTS - 1));
    const EffectDef& e = EFFECTS[p.effect];
    p.palette = constrain(q["palette"] | 0, 0, npal - 1);
    // (a backup from before the overlay was global has sparkle settings per preset: ignored)
    p.mirror = ((q["mirror"] | false) ? 1 : 0) | ((q["mirrorX"] | false) ? 2 : 0);
    JsonArray ps = q["params"].as<JsonArray>();
    if (oldOrder || metres) {  // a backup from before 2026-11-19: old order and/or metres
        for (int j = 0; j < e.n; j++)
            if (e.params[j].rel) p.p[j] /= 20.f;  // the defaults for anything missing, in metres too
        effectsSwapCentres(p.effect, p.p);         // and with the old centres
        if (oldOrder) effectsParamsToOldOrder(p.effect, p.p);
        for (int j = 0; j < e.n && j < (int)ps.size(); j++) p.p[j] = ps[j].as<float>();
        if (oldOrder) effectsParamsFromOldOrder(p.effect, p.p);
        effectsMetresToPercent(p.effect, p.p);
        effectsSwapCentres(p.effect, p.p);
        for (int j = 0; j < e.n; j++) p.p[j] = constrain(p.p[j], e.params[j].min, e.params[j].max);
    } else {
        if (centres) effectsSwapCentres(p.effect, p.p);  // the defaults, so they swap back below
        for (int j = 0; j < e.n && j < (int)ps.size(); j++) p.p[j] = ps[j].as<float>();
        if (centres) effectsSwapCentres(p.effect, p.p);
        for (int j = 0; j < e.n; j++) p.p[j] = constrain(p.p[j], e.params[j].min, e.params[j].max);
    }
    PresetSync& sy = b.sync;
    sy.timing = constrain(q["timing"] | 0, 0, (int)TIMING_BEATS);
    sy.beatsExp = constrain(q["beatsExp"] | 2, 0, 6);
    sy.reverse = (q["reverse"] | false) ? 1 : 0;
    sy.pulse = constrain(q["pulse"] | 0.f, 0.f, 1.f);
    bodySetCharacter(b, (uint8_t)(q["character"] | 0));  // missing in older files: none
    bodySetFollow(b, q["follow"] | 1.f);
    JsonArray ms = q["motions"].as<JsonArray>();
    for (int m = 0; m < MOTIONS; m++) {
        Motion& mo = b.motion[m];
        mo = {};
        mo.seconds = 8;
        mo.beatsExp = 3;
        mo.to = 1;
        if (m >= (int)ms.size()) continue;
        JsonObject j = ms[m];
        mo.target = constrain(j["target"] | 0, 0, (int)e.n);
        if (oldOrder && mo.target) mo.target = effectsParamFromOldOrder(p.effect, mo.target - 1) + 1;
        if ((centres || metres) && mo.target) mo.target = effectsSwapCentreParam(p.effect, mo.target - 1) + 1;
        mo.shape = constrain(j["shape"] | 0, 0, NUM_SHAPES - 1);
        mo.inBeats = (j["inBeats"] | false) ? 1 : 0;
        mo.beatsExp = constrain(j["beatsExp"] | 3, 0, 6);
        const int src = j["music"] | -1;  // by the music (missing in older files)
        if (src >= 0 && src < MUSIC_SOURCES)
            mo.inBeats = 2, mo.beatsExp = src, mo.shape = signalMapPack(j["toggle"] | false, j["filter"] | 0, j["curve"] | 0);
        mo.from = j["from"] | 0.f;
        mo.to = j["to"] | 1.f;
        if (metres && mo.target) {
            mo.from = effectsMetresToPercent(p.effect, mo.target - 1, mo.from);
            mo.to = effectsMetresToPercent(p.effect, mo.target - 1, mo.to);
        }
        mo.seconds = constrain(j["seconds"] | 8.f, 0.f, 3600.f);  // a music Animation: its high mark, 0..1
        mo.phase = constrain(j["phase"] | 0.f, 0.f, 1.f);
    }
    JsonArray sq = q["steps"].as<JsonArray>();  // missing in backups from before Strobe
    for (int k = 0; k < SEQ_LANES; k++) b.steps.lane[k] = k < (int)sq.size() ? sq[k].as<uint32_t>() : 0;
    {  // the slider maps (missing in older files: all on Auto)
        JsonArray mq = q["maps"].as<JsonArray>();
        for (int j = 0; j < MAXP && j < (int)mq.size(); j++) {
            JsonObject x = mq[j];
            SliderMap& sm = b.maps.m[j];
            const int src = x["source"] | (int)SM_AUTO;
            sm.source = (src == SM_AUTO || src == SM_OFF || (src >= 0 && src < MUSIC_SOURCES)) ? (uint8_t)src : SM_AUTO;
            sm.steps = (uint8_t)((x["steps"] | 0) & (SM_STEPS | SM_IN_TURN));
            sm.lo = constrain(x["lo"] | 0, 0, 255);
            sm.hi = constrain(x["hi"] | 255, 0, 255);
            if (x["set"] | false) sm.from = x["from"] | 0.f, sm.to = x["to"] | 0.f, sm.steps |= SM_RANGE_SET;
        }
    }
}

static void settingsApply(JsonDocument& d) {
    // Output, Link
    JsonObject o = d["output"];
    IPAddress t;
    if (o["target"].is<const char*>() && t.fromString(o["target"].as<const char*>())) settings.target = (uint32_t)t;
    settings.brightness = constrain(o["brightness"] | (int)settings.brightness, 0, 255);
    settings.gamma = constrain(o["gamma"] | settings.gamma, 1.f, 3.f);
    JsonObject l = d["link"];
    linkSettings.enabled = (l["enabled"] | (linkSettings.enabled != 0)) ? 1 : 0;
    linkSettings.bpm = constrain(l["bpm"] | linkSettings.bpm, 20.f, 999.f);
    linkSettings.latencyMs = constrain(l["latency"] | linkSettings.latencyMs, 0.f, 500.f);
    JsonObject mu = d["music"];  // missing in files from before Music in
    if (!mu.isNull()) {
        musicSettings.enabled = (mu["enabled"] | false) ? 1 : 0;
        musicSettings.universe = constrain(mu["universe"] | 100, 1, 63999);
        musicSettings.address = constrain(mu["address"] | 1, 1, 512 - MUSIC_CHANNELS + 1);
        musicSettings.depth = constrain(mu["depth"] | 1.f, 0.f, 3.f);
        musicSettings.pick = (mu["pick"] | false) ? 1 : 0;
        musicSettings.ignoreRoles = (mu["keepOn"] | false) ? 1 : 0;
        musicSettings.accents = constrain(mu["accents"] | 0.4f, 0.f, 1.f);
        musicSettings.hits = (mu["hits"] | true) ? 1 : 0;
        sliderMapRestore(musicSettings.level, mu["levelMap"], SliderMap{SM_OFF, 0, 0, 255, 0, 0});
        musicSave();
    }
    // Layout
    if (d["layout"].is<JsonObject>()) {
        JsonObject y = d["layout"];
        Layout lay = layout;
        lay.nx = constrain(y["nx"] | (int)lay.nx, 1, MAX_X);
        lay.ny = constrain(y["ny"] | (int)lay.ny, 1, MAX_Y);
        lay.length = y["length"] | lay.length;
        lay.aspect = y["aspect"] | lay.aspect;
        lay.measured = (y["measured"] | (lay.measured != 0)) ? 1 : 0;
        JsonArray ru = y["rowUni"].as<JsonArray>();
        const int n = min((int)ru.size(), MAX_Y);
        for (int b = 0; b < n; b++) lay.rowUni[b] = constrain(ru[b].as<int>(), 0, 32767);
        layoutFillUniverses(lay, n, n ? lay.rowUni[0] : 0);
        JsonArray ro = y["rowOrder"].as<JsonArray>();
        for (int b = 0; b < MAX_Y; b++) rowOrder[b] = b < (int)ro.size() ? constrain(ro[b].as<int>(), 0, NUM_ORDERS - 1) : 0;
        layout = lay;
        storeSaveLayout();
    }
    // Network (with the hotspot password)
    if (d["network"].is<JsonObject>()) {
        JsonObject n = d["network"];
        if (n["name"].is<const char*>()) netSettings.name = n["name"].as<const char*>();
        if (n["fallback"].is<const char*>()) {
            String s = n["fallback"].as<const char*>();
            IPAddress ip;
            if (!s.length()) netSettings.fallbackIp = IPAddress(0, 0, 0, 0);
            else if (ip.fromString(s)) netSettings.fallbackIp = ip;
        }
        if (n["fixed"].is<bool>()) netSettings.fixedIp = n["fixed"].as<bool>();
        IPAddress m;
        if (n["mask"].is<const char*>() && ipField(n["mask"], m) && maskOk(m)) netSettings.netmask = m;
        if (n["gateway"].is<const char*>()) ipField(n["gateway"], netSettings.gateway);
        if (n["hotspotPassword"].is<const char*>()) netSettings.apPass = n["hotspotPassword"].as<const char*>();
        netSave();
    }
    storeSaveNow();
}

// Loads a settings file and restarts. Checked first: a file that doesn't fit changes nothing.
static void handleRestore() {
    JsonDocument d;
    if (!readBody(d)) return;
    const String bad = settingsCheck(d);
    if (bad.length()) {
        reply(400, "text/plain", bad);
        return;
    }
    settingsApply(d);
    reply(200, "application/json", "{\"restarting\":true}");
    restartRequested = true;
    restartAt = millis();
}

// The presets a board starts with: a settings file built in (src/factory_settings.h, made with
// scripts/make_factory.py from a backup)
// Factory palettes added later (2026-11-28, for the louder vibes): on a new board after the file's,
// and offered by Add factory palettes (with the file's own) on a board with its own list
static const char CLUB_PALETTES[] = R"json([
{"name":"Electric","colors":["#0018ff","#00e0ff","#ffffff"],"vibe":[16,96]},
{"name":"Neon","colors":["#ff00d0","#00f0ff"],"vibe":[64,96]},
{"name":"Acid","colors":["#40ff00","#8000ff"],"vibe":[96,128]},
{"name":"Strobe red","colors":["#ff0000","#ffffff"],"vibe":[128,128]},
{"name":"Gold rush","colors":["#ffa800","#ffffff"],"vibe":[32,64]},
{"name":"Laser show","colors":["#ff0000","#00ff00","#0000ff"],"vibe":[64,96]},
{"name":"Police","colors":["#ff0000","#ffffff","#0000ff"],"vibe":0}])json";

// The factory palettes (the file's, then the club colours) parsed, and the file's head; the
// presets only counted (they are read one at a time: FactoryPresets). Factory palette k and preset
// k are what origin k + 1 points at.
struct Factory {
    JsonDocument f, c;
    JsonArray pal[2];
    int nPresets = 0;
    bool ok = false;
    Factory() {
        JsonDocument fl;
        for (const char* k : {"paramOrder", "current", "output", "auto", "sparkle", "effectBrightness", "sparkleBrightness", "palettes"})
            fl[k] = true;
        fl["presets"][0]["name"] = true;
        ok = !deserializeJson(f, FACTORY_SETTINGS, DeserializationOption::Filter(fl)) && !deserializeJson(c, CLUB_PALETTES);
        if (!ok) return;
        pal[0] = f["palettes"].as<JsonArray>();
        pal[1] = c.as<JsonArray>();
        nPresets = min((int)f["presets"].size(), MAX_PRESETS);
    }
    int palettes() const { return min((int)(pal[0].size() + pal[1].size()), MAX_PALETTES); }
    int presetsN() const { return nPresets; }
    JsonObject palette(int k) const { return k < (int)pal[0].size() ? pal[0][k] : pal[1][k - pal[0].size()]; }
    int order() const { return f["paramOrder"] | 1; }
};

// The factory presets in order, one at a time (a few KB each instead of the whole list at once)
struct FactoryPresets {
    const char* p = nullptr;
    FactoryPresets() {
        const char* s = strstr(FACTORY_SETTINGS, "\"presets\":");
        if (s) p = strchr(s, '[');
        if (p) p++;
    }
    bool next(JsonDocument& d) {
        if (!p) return false;
        while (*p == ',' || isspace((unsigned char)*p)) p++;
        if (*p != '{') return false;
        const char* e = p;  // to its closing brace (braces in strings don't count)
        int depth = 0;
        bool str = false;
        for (; *e; e++) {
            if (str) {
                if (*e == '\\' && e[1]) e++;
                else if (*e == '"') str = false;
            } else if (*e == '"') str = true;
            else if (*e == '{') depth++;
            else if (*e == '}' && --depth == 0) break;
        }
        if (!*e) return false;
        const bool ok = !deserializeJson(d, p, e + 1 - p);
        p = e + 1;
        return ok;
    }
};

uint32_t webFactoryMark() {
    uint32_t h = 2166136261u;  // FNV-1a over both texts
    for (const char* t : {FACTORY_SETTINGS, CLUB_PALETTES})
        for (const char* c = t; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    return h ? h : 1;
}

// The factory palettes this list lacks (by origin), at the end. How many were added
static int paletteAddFactory(Factory& fa) {
    int added = 0;
    for (int k = 0; k < fa.palettes() && paletteCount < MAX_PALETTES; k++) {
        bool have = false;
        for (int j = 0; j < paletteCount && !have; j++) have = paletteOrigin[j] == k + 1;
        if (have) continue;
        paletteFromJson(fa.palette(k), palettes[paletteCount], paletteVibes[paletteCount]);
        paletteOrigin[paletteCount++] = k + 1;
        added++;
    }
    if (added) storeMarkDirty();
    return added;
}
static int paletteAddFactory() {
    Factory fa;
    return fa.ok ? paletteAddFactory(fa) : 0;
}

// A factory preset into b, its palette found by origin in the palettes now
static void presetFromFactory(Factory& fa, JsonObject q, PresetBody& b) {
    const int o = fa.order();
    presetFromJson(q, b, MAX_PALETTES, o < 2, o < 3, o < 4);
    const int fp = q["palette"] | 0;
    b.p.palette = 0;
    for (int j = 0; j < paletteCount; j++)
        if (paletteOrigin[j] == fp + 1) b.p.palette = j;
}

// The looks around the lists, from a presets file's head: which preset plays, Auto, Sparkle,
// effect and sparkle brightness
static void looksFromJson(JsonObject h) {
    settings.current = constrain(h["current"] | (int)settings.current, 0, presetCount - 1);
    JsonObject a = h["auto"];
    autoSettings.enabled = (a["enabled"] | false) ? 1 : 0;
    autoSettings.inBars = (a["inBars"] | (autoSettings.inBars != 0)) ? 1 : 0;
    autoSettings.barsExp = constrain(a["barsExp"] | (int)autoSettings.barsExp, -2, 6);
    autoSettings.seconds = constrain(a["seconds"] | autoSettings.seconds, 1.f, 3600.f);
    autoSettings.shuffle = (a["shuffle"] | (autoSettings.shuffle != 0)) ? 1 : 0;
    switchFadeBeats = constrain(a["fade"] | SWITCH_FADE_DEFAULT, 0.f, SWITCH_FADE_MAX);
    sparkleSettings = {0, 0, 0, 0, 1.2f};
    if (h["sparkle"].is<JsonObject>()) sparkleFromJson(h["sparkle"].as<JsonObject>());
    JsonObject o = h["output"];  // (older files: under output)
    levels.effect = constrain(h["effectBrightness"] | (o["effectBrightness"] | 255), 0, 255);
    levels.sparkle = constrain(h["sparkleBrightness"] | (o["sparkleBrightness"] | 255), 0, 255);
    storeMarkDirty();
}

// The factory lists, written as the board's (marked as the factory ones until changed)
bool webLoadFactory(bool withLooks, bool settingsFound) {
    Factory fa;
    if (!fa.ok || fa.presetsN() < 1 || fa.palettes() < 1) return false;
    const int np = fa.palettes();
    Palette* pals = (Palette*)calloc(np, sizeof(Palette));
    PresetBody* b = (PresetBody*)malloc(sizeof(PresetBody));
    bool ok = pals && b && presetsStageBegin();
    uint16_t vib[MAX_PALETTES];
    uint8_t org[MAX_PALETTES];
    for (int k = 0; ok && k < np; k++) {
        paletteFromJson(fa.palette(k), pals[k], vib[k]);
        org[k] = k + 1;
    }
    const int o = fa.order();
    FactoryPresets fp;
    for (int k = 0; ok && k < fa.presetsN(); k++) {
        JsonDocument q;
        ok = fp.next(q);
        if (!ok) break;
        presetFromJson(q.as<JsonObject>(), *b, np, o < 2, o < 3, o < 4);  // (palette k of the file is palette k here)
        ok = presetsStageAdd(*b, k + 1, q["auto"] | true);
    }
    ok = ok && presetsStageCommit(pals, vib, org, np, webFactoryMark());
    if (!ok) presetsStageAbort();
    free(pals);
    free(b);
    if (!ok) return false;
    if (withLooks) looksFromJson(fa.f.as<JsonObject>());
    if (!settingsFound) {
        settings.brightness = constrain(fa.f["output"]["brightness"] | (int)settings.brightness, 0, 255);
        settings.gamma = constrain(fa.f["output"]["gamma"] | settings.gamma, 1.f, 3.f);
    }
    storeSaveNow();
    return true;
}

// The presets file: palettes, presets and the looks around them (which preset plays, Auto,
// Sparkle, effect and sparkle brightness). Never output, layout or network: loading someone's
// presets leaves the ceiling as it is.
static void handlePresetsFileGet() {
    JsonDocument d;
    d["beamledPresets"] = 1;  // file format
    d["paramOrder"] = 4;
    d["build"] = BUILD;
    d["current"] = settings.current;
    JsonObject a = d["auto"].to<JsonObject>();
    a["enabled"] = autoSettings.enabled != 0;
    a["inBars"] = autoSettings.inBars != 0;
    a["barsExp"] = autoSettings.barsExp;
    a["seconds"] = autoSettings.seconds;
    a["shuffle"] = autoSettings.shuffle != 0;
    a["fade"] = switchFadeBeats;
    sparkleJson(d["sparkle"].to<JsonObject>());
    d["effectBrightness"] = levels.effect;
    d["sparkleBrightness"] = levels.sparkle;
    sendJson(d);
    replyTail = listsTailWhole;  // "palettes" and "presets", one at a time
}

// Loading a presets file, one item per request (any size, little memory): {begin: head},
// {palette: ...} each, {preset: ...} each, {end: true}. The presets are written aside as they come
// and replace the board's only at the end; {abort: true} (or a broken file) drops them.
// {reset: "reset"}: Reset factory presets (the user's own are deleted).
static struct {
    bool on = false;
    int pal = 0, pre = 0, order = 4;
    Palette* pals = nullptr;  // [MAX_PALETTES] while loading
    uint16_t vib[MAX_PALETTES];
    uint8_t org[MAX_PALETTES];
    // An older file without factory marks: the factory items found by name (each once)
    char (*facPal)[16] = nullptr;
    char (*facPre)[20] = nullptr;
    int nFacPal = 0, nFacPre = 0;
    uint8_t usedPal[(MAX_PALETTES + 7) / 8];
    uint8_t usedPre[(MAX_PRESETS + 7) / 8];
    JsonDocument head;
} incoming;
static void incomingEnd() {
    incoming.on = false;
    incoming.head.clear();
    free(incoming.pals), incoming.pals = nullptr;
    free(incoming.facPal), incoming.facPal = nullptr;
    free(incoming.facPre), incoming.facPre = nullptr;
    incoming.nFacPal = incoming.nFacPre = 0;
}
static void handlePresetsFile() {
    JsonDocument d;
    if (!readBody(d)) return;
    auto fail = [](const String& why) {
        presetsStageAbort();
        incomingEnd();
        reply(400, "text/plain", why + " (the presets are as they were)");
    };
    if (d["reset"] == "reset") {  // typed by hand on the page: the factory presets and palettes alone
        presetsStageAbort();
        incomingEnd();
        if (!webLoadFactory(false, true)) { reply(500, "text/plain", "not reset (the presets are as they were)"); return; }
        {  // nothing half-way to an old preset number; on or off as it was
            const bool on = engineOn();
            engineSelect(settings.current);
            engineSetOn(on);
        }
        engineResetEffect();
        webChanged();
        handleState();
        return;
    }
    if (d["begin"].is<JsonObject>()) {
        incomingEnd();
        incoming.pals = (Palette*)calloc(MAX_PALETTES, sizeof(Palette));
        if (!incoming.pals || !presetsStageBegin()) { fail("out of memory"); return; }
        incoming.on = true;
        incoming.pal = incoming.pre = 0;
        incoming.head.set(d["begin"]);
        incoming.order = incoming.head["paramOrder"] | 1;
        if (!(incoming.head["beamledPresets"] | 0)) {  // an older file: factory items by name (only the names read)
            JsonDocument fl, f, c;
            fl["palettes"][0]["name"] = true;
            fl["presets"][0]["name"] = true;
            JsonDocument cl;
            cl[0]["name"] = true;
            if (!deserializeJson(f, FACTORY_SETTINGS, DeserializationOption::Filter(fl)) &&
                !deserializeJson(c, CLUB_PALETTES, DeserializationOption::Filter(cl))) {
                JsonArray fp = f["palettes"], cp = c.as<JsonArray>(), pr = f["presets"];
                const int np = min((int)(fp.size() + cp.size()), MAX_PALETTES), nr = min((int)pr.size(), MAX_PRESETS);
                incoming.facPal = (char (*)[16])calloc(np, 16);
                incoming.facPre = (char (*)[20])calloc(nr, 20);
                if (incoming.facPal && incoming.facPre) {
                    incoming.nFacPal = np;
                    incoming.nFacPre = nr;
                    for (int k = 0; k < np; k++)
                        strlcpy(incoming.facPal[k], (k < (int)fp.size() ? fp[k] : cp[k - fp.size()])["name"] | "", 16);
                    for (int k = 0; k < nr; k++) strlcpy(incoming.facPre[k], pr[k]["name"] | "", 20);
                }
            }
        }
        memset(incoming.usedPal, 0, sizeof(incoming.usedPal));
        memset(incoming.usedPre, 0, sizeof(incoming.usedPre));
        reply(200, "application/json", "{}");
        return;
    }
    if (!incoming.on) { reply(400, "text/plain", "begin first"); return; }
    if (d["abort"] | false) { fail("not loaded"); return; }
    if (d["palette"].is<JsonObject>()) {
        JsonObject q = d["palette"];
        if (incoming.pre || incoming.pal >= MAX_PALETTES || !q["colors"].is<JsonArray>()) { fail("bad palette"); return; }
        const int k = incoming.pal++;
        paletteFromJson(q, incoming.pals[k], incoming.vib[k]);
        int f = q["factory"] | -1;
        uint8_t* used = incoming.usedPal;
        if (f >= MAX_PALETTES || (f >= 0 && used[f / 8] >> (f % 8) & 1)) f = -1;  // each factory palette once: a second is the user's own
        for (int x = 0; f < 0 && x < incoming.nFacPal; x++)
            if (!(used[x / 8] >> (x % 8) & 1) && !strcmp(incoming.facPal[x], incoming.pals[k].name)) f = x;
        if (f >= 0) used[f / 8] |= 1 << (f % 8);
        incoming.org[k] = f >= 0 && f < 255 ? f + 1 : 0;
        reply(200, "application/json", "{}");
        return;
    }
    if (d["preset"].is<JsonObject>()) {
        JsonObject q = d["preset"];
        if (!incoming.pal || incoming.pre >= MAX_PRESETS || !q["params"].is<JsonArray>()) { fail("bad preset"); return; }
        PresetBody* b = (PresetBody*)malloc(sizeof(PresetBody));
        if (!b) { fail("out of memory"); return; }
        const int o = incoming.order;
        presetFromJson(q, *b, incoming.pal, o < 2, o < 3, o < 4);
        int f = q["factory"] | -1;
        if (f >= MAX_PRESETS || (f >= 0 && incoming.usedPre[f / 8] >> (f % 8) & 1)) f = -1;  // each factory preset once
        if (f >= 0) incoming.usedPre[f / 8] |= 1 << (f % 8);
        for (int x = 0; f < 0 && x < incoming.nFacPre; x++)
            if (!(incoming.usedPre[x / 8] >> (x % 8) & 1) && !strcmp(incoming.facPre[x], b->p.name)) f = x, incoming.usedPre[x / 8] |= 1 << (x % 8);
        const bool ok = presetsStageAdd(*b, f >= 0 && f < 255 ? f + 1 : 0, q["auto"] | true);
        free(b);
        if (!ok) { fail("the flash is full"); return; }
        incoming.pre++;
        reply(200, "application/json", "{}");
        return;
    }
    if (d["end"] | false) {
        if (!incoming.pre) { fail("no presets in the file"); return; }
        if (!presetsStageCommit(incoming.pals, incoming.vib, incoming.org, incoming.pal, 0)) {
            fail("the flash is too full to save it all");
            return;
        }
        looksFromJson(incoming.head.as<JsonObject>());
        incomingEnd();
        {  // nothing half-way to an old preset number; on or off as it was
            const bool on = engineOn();
            engineSelect(settings.current);
            engineSetOn(on);
        }
        engineResetEffect();
        storeSaveNow();
        webChanged();
        handleState();
        return;
    }
    reply(400, "text/plain", "begin, palette, preset, end, abort or reset");
}

// Restart button on the page (it asks first): a normal start, unless the button is held
static void handleRestart() {
    reply(200, "application/json", "{\"restarting\":true}");
    restartRequested = true;
    restartAt = millis();
}

// /api/nvs: everything in the settings store, by namespace (read only): key, type, bytes; blobs
// and strings take one 32-byte entry per 32 bytes plus a header, small values one entry
static void handleNvs() {
    JsonDocument d;
    JsonArray items = d["items"].to<JsonArray>();
    nvs_iterator_t it = nvs_entry_find("nvs", nullptr, NVS_TYPE_ANY);
    while (it) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        JsonObject o = items.add<JsonObject>();
        o["ns"] = info.namespace_name;
        o["key"] = info.key;
        o["type"] = (int)info.type;
        size_t len = 0;
        nvs_handle_t h;
        if (nvs_open(info.namespace_name, NVS_READONLY, &h) == ESP_OK) {
            if (info.type == NVS_TYPE_BLOB) nvs_get_blob(h, info.key, nullptr, &len);
            else if (info.type == NVS_TYPE_STR) nvs_get_str(h, info.key, nullptr, &len);
            nvs_close(h);
        }
        o["bytes"] = len;
        it = nvs_entry_next(it);
    }
    nvs_stats_t ns;
    if (nvs_get_stats(nullptr, &ns) == ESP_OK) {
        d["used"] = ns.used_entries;
        d["free"] = ns.free_entries;
        d["total"] = ns.total_entries;
        d["namespaces"] = ns.namespace_count;
    }
    sendJson(d);
}

// /api/coredump: the core dump partition as it is (64 KB). The firmware writes the crashed task's
// stacks there when it panics; decode on the PC with esp-coredump and that build's firmware.elf.
static void handleCoredump() {
    replyPart = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, nullptr);
    if (!replyPart) { reply(404, "text/plain", "no coredump partition"); return; }
    replyCode = 200;
    replyType = "application/octet-stream";
}

// /api/bench?e=<effect>&frames=<n>: ms per frame to render it (palette 1, default parameters).
// Holds the render loop for that long, so ask for one effect at a time.
static void handleBench() {
    static CRGB lw[256], ll[256];
    buildLut(palettes[0], lw, true);
    buildLut(palettes[0], ll, false);
    const int e = hasArg("e") ? arg("e").toInt() : 0;
    const int frames = constrain(hasArg("frames") ? arg("frames").toInt() : 5, 1, 40);
    JsonDocument d;
    // How many network connections (lwIP sockets, 16 in all) are free right now
    int fds[16], n = 0;
    while (n < 16 && (fds[n] = socket(AF_INET, SOCK_DGRAM, 0)) >= 0) n++;
    for (int k = 0; k < n; k++) close(fds[k]);
    d["socketsFree"] = n;
    nvs_stats_t ns;  // the settings store: entries of 32 bytes, 126 to a 4 KB page
    if (nvs_get_stats(nullptr, &ns) == ESP_OK) {
        d["nvsUsed"] = ns.used_entries;
        d["nvsFree"] = ns.free_entries;
        d["nvsTotal"] = ns.total_entries;
    }
    d["saves"] = storeSaves();
    d["saveFails"] = storeSaveFails();
    d["saveFailKey"] = storeSaveFailKey();
    d["marks"] = storeMarks();
    d["dirtyMs"] = storeDirtyMs();
    d["effect"] = e < NUM_EFFECTS && e >= 0 ? EFFECTS[e].name : "?";
    d["ms"] = effectsBenchmark(e, lw, ll, frames, hasArg("m") && arg("m").toInt() != 0);
    sendJson(d);
}

struct Route {
    const char* path;
    int method;  // HTTP_GET, HTTP_POST, or -1 for both
    void (*handler)();
};
static const Route ROUTES[] = {
    {"/api/state", HTTP_GET, handleState},       {"/api/effects", HTTP_GET, handleEffects},
    {"/api/status", HTTP_GET, handleStatus},     {"/api/set", HTTP_POST, handleSet},
    {"/api/preset", HTTP_POST, handlePreset},
    {"/api/preset", HTTP_GET, handlePresetGet},    {"/api/presets", HTTP_POST, handlePresetList},
    {"/api/palette", HTTP_POST, handlePalette},  {"/api/palettes", HTTP_POST, handlePaletteList},
     {"/api/layout", HTTP_POST, handleLayout},
    {"/api/link", HTTP_POST, handleLink},        {"/api/music", HTTP_POST, handleMusic},        {"/api/auto", HTTP_POST, handleAuto},
    {"/api/sparkle", HTTP_POST, handleSparkle},
           {"/api/net", HTTP_GET, handleNetGet},
    {"/api/restart", HTTP_POST, handleRestart},
    {"/api/backup", HTTP_GET, handleBackup},
    {"/api/restore", HTTP_POST, handleRestore},
    {"/api/presetsfile", HTTP_GET, handlePresetsFileGet},
    {"/api/presetsfile", HTTP_POST, handlePresetsFile},
    {"/api/nvs", HTTP_GET, handleNvs},
    {"/api/net", HTTP_POST, handleNetSet},
    {"/api/bench", HTTP_GET, handleBench},
    {"/api/coredump", HTTP_GET, handleCoredump},
};
static const int NUM_ROUTES = sizeof(ROUTES) / sizeof(ROUTES[0]);
static_assert(sizeof(ROUTES) / sizeof(ROUTES[0]) <= 32, "routeHeap has 32 places");
static void routeHeapJson(JsonObject o) {
    for (int k = 0; k < NUM_ROUTES; k++)
        if (routeHeap[k] > 0) o[ROUTES[k].path] = routeHeap[k];
}

static const char* statusLine(int code) {
    switch (code) {
        case 200: return "200 OK";
        case 302: return "302 Found";
        case 400: return "400 Bad Request";
        case 404: return "404 Not Found";
        default: return "500 Internal Server Error";
    }
}

// The page itself, for a browser asking for /
esp_err_t webPage(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");  // a new firmware's page at once
    return httpd_resp_send(req, WEB_PAGE, strlen_P(WEB_PAGE));
}

// Anything a browser asks for that isn't there: the page (phones probe random addresses on the
// hotspot to find a captive portal)
esp_err_t webRedirect(httpd_req_t* req) {
    // Back to the address the request came in on: the hotspot's for a phone on it, the cable's
    // otherwise (in config mode both run)
    IPAddress at = netCurrentIp();
    struct sockaddr_in6 sa = {};
    socklen_t sl = sizeof(sa);
    if (getsockname(httpd_req_to_sockfd(req), (struct sockaddr*)&sa, &sl) == 0) {
        if (sa.sin6_family == AF_INET) at = IPAddress(((struct sockaddr_in*)&sa)->sin_addr.s_addr);
        else if (sa.sin6_family == AF_INET6) at = IPAddress(sa.sin6_addr.un.u32_addr[3]);  // v4-mapped
    }
    const String to = "http://" + at.toString() + "/";
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", to.c_str());
    return httpd_resp_send(req, nullptr, 0);
}

// A new firmware from the page (Config > Firmware): the file's bytes as the request body, written
// to the other app slot as they come (no engine lock: the render loop waits, the lights hold their
// last picture). The board starts it once it is whole, checked and marked as beamLED's.
// In every build, with its build time after it (the page shows that); a file without it is refused.
static const char FIRMWARE_MARK[] = "beamLED firmware image, built " __DATE__ " " __TIME__;
static constexpr size_t FIRMWARE_MARK_LEN = sizeof("beamLED firmware image, built ") - 1;
static esp_err_t firmwareUpload(httpd_req_t* req) {
    auto answer = [req](const char* status, const char* text) {
        httpd_resp_set_status(req, status);
        httpd_resp_set_type(req, "text/plain");
        return httpd_resp_send(req, text, HTTPD_RESP_USE_STRLEN);
    };
    const size_t len = req->content_len;
    const esp_partition_t* part = esp_ota_get_next_update_partition(nullptr);
    if (!part) return answer("500 Internal Server Error", "no room for an update on this board");
    if (len < 65536) return answer("400 Bad Request", "not a firmware file");
    if (len > part->size) return answer("400 Bad Request", "the file is larger than this board's firmware slot");
    uint8_t* buf = (uint8_t*)malloc(4096);
    if (!buf) return answer("500 Internal Server Error", "out of memory");
    netSetOtaActive(true);
    esp_ota_handle_t h = 0;
    esp_err_t e = esp_ota_begin(part, len, &h);  // erases what the file needs
    const char* why = e == ESP_OK ? nullptr : "the flash could not be prepared";
    size_t got = 0, markAt = 0;
    bool marked = false;
    while (!why && got < len) {
        const int n = httpd_req_recv(req, (char*)buf, min(len - got, (size_t)4096));
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) { why = "the upload broke off"; break; }
        if (got == 0 && buf[0] != 0xE9) { why = "not a firmware file"; break; }
        for (int i = 0; i < n && !marked; i++) {  // the mark, also across pieces (its first letter is unique in it)
            if (buf[i] == (uint8_t)FIRMWARE_MARK[markAt]) marked = ++markAt == FIRMWARE_MARK_LEN;
            else markAt = buf[i] == (uint8_t)FIRMWARE_MARK[0] ? 1 : 0;
        }
        if (esp_ota_write(h, buf, n) != ESP_OK) { why = "writing the flash failed"; break; }
        got += n;
    }
    free(buf);
    if (!why && !marked) why = "not a beamLED firmware";
    if (!why && esp_ota_end(h) != ESP_OK) why = "the file is damaged (check failed)";  // ends h either way
    else if (why && e == ESP_OK) esp_ota_abort(h);
    if (!why && esp_ota_set_boot_partition(part) != ESP_OK) why = "could not switch to the new firmware";
    if (why) {
        netSetOtaActive(false);
        Serial.printf("Firmware upload refused: %s\n", why);
        return answer("400 Bad Request", why);
    }
    Serial.printf("Firmware installed (%u bytes), restarting\n", (unsigned)len);
    restartRequested = true;
    restartAt = millis();
    return answer("200 OK", "installed");
}

// /api/...: false when there is no such address (the caller answers)
bool webApi(httpd_req_t* req, esp_err_t& result) {
    char path[48];
    strlcpy(path, req->uri, sizeof(path));
    if (char* q = strchr(path, '?')) *q = 0;
    if (!strcmp(path, "/api/firmware") && req->method == HTTP_POST) {
        result = firmwareUpload(req);
        return true;
    }
    const Route* route = nullptr;
    for (const Route& r : ROUTES)
        if (!strcmp(path, r.path) && (r.method < 0 || r.method == (int)req->method)) route = &r;
    if (!route) return false;

    rqQuery = "";
    const size_t ql = httpd_req_get_url_query_len(req);
    if (ql) {
        char* q = (char*)malloc(ql + 1);
        if (q && httpd_req_get_url_query_str(req, q, ql + 1) == ESP_OK) rqQuery = q;
        free(q);
    }
    rqBody = "";
    if (req->content_len > 0 && req->content_len <= 24576) {  // a settings file fits
        char* b = (char*)malloc(req->content_len + 1);
        size_t got = 0;
        while (b && got < req->content_len) {
            const int n = httpd_req_recv(req, b + got, req->content_len - got);
            if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
            if (n <= 0) break;
            got += n;
        }
        if (b) {
            b[got] = 0;
            rqBody = b;
        }
        free(b);
    }

    rq = req;
    replyCode = 0;
    replyCache = false;
    replyJson = false;
    const uint32_t heapBefore = ESP.getFreeHeap();
    {
        EngineLock lock;
        route->handler();
    }
    {  // memory the reply took while it was built (the most per route), for /api/state routeHeap
        const int k = route - ROUTES, took = (int)heapBefore - (int)ESP.getFreeHeap();
        if (k >= 0 && k < NUM_ROUTES && took > routeHeap[k]) routeHeap[k] = took;
    }
    rq = nullptr;
    rqBody = String();
    if (!replyCode) reply(500, "text/plain", "no reply");
    httpd_resp_set_status(req, statusLine(replyCode));
    httpd_resp_set_type(req, replyType);
    if (replyCache) httpd_resp_set_hdr(req, "Cache-Control", "public, max-age=31536000, immutable");
    if (replyPart) {
        static char buf[1024];
        result = ESP_OK;
        for (size_t o = 0; o < replyPart->size && result == ESP_OK; o += sizeof(buf)) {
            result = esp_partition_read(replyPart, o, buf, sizeof(buf));
            if (result == ESP_OK) result = httpd_resp_send_chunk(req, buf, sizeof(buf));
        }
        if (result == ESP_OK) result = httpd_resp_send_chunk(req, nullptr, 0);
        replyPart = nullptr;
    } else if (replyJson) {
        ChunkOut out{req};
        serializeJson(replyDoc, out);
        replyDoc.clear();  // its memory back before the tail is written
        if (replyTail) {
            const char close = out.unwrite();  // the document's closing } (or ] of a list)
            replyTail(out);
            out.write(close);
            replyTail = nullptr;
        }
        out.flush();
        result = out.err == ESP_OK ? httpd_resp_send_chunk(req, nullptr, 0) : out.err;
        replyDoc.clear();
        replyJson = false;
    } else {
        result = httpd_resp_send(req, replyBody.c_str(), replyBody.length());
    }
    replyBody = String();
    return true;
}

void webBegin() {}  // the HTTP server is started with OSCQuery, once the network is up

void webHandle() {
    if (restartRequested && millis() - restartAt > 500) ESP.restart();
}
