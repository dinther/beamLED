#include "store.h"
#include "effects.h"
#include "engine.h"
#include "music_block.h"

#include <Arduino.h>
#include <IPAddress.h>
#include <Preferences.h>
#include <nvs.h>

// Settings (output, Link, Auto, Sparkle, levels, layout) are kept under "beamled"; the presets and
// palettes under "looks": the preset list ("plist": each preset's key, origin and In Auto, in
// order), each preset under its own key ("p<id>": a PresetBody), the palettes ("pals", "pvibes",
// "lorig") and, while they are the factory ones as loaded, that firmware's mark ("fact").

Palette* palettes = nullptr;  // [MAX_PALETTES], from the heap: static DRAM is full
int paletteCount = 0;
uint16_t paletteVibes[MAX_PALETTES];
uint8_t paletteOrigin[MAX_PALETTES];

int presetCount = 0;
Settings settings;
Layout layout;
uint8_t rowOrder[MAX_Y];  // all RGB until set
LinkSettings linkSettings;
AutoSettings autoSettings;
float switchFadeBeats = SWITCH_FADE_DEFAULT;
SparkleSettings sparkleSettings;
Levels levels = {255, 255};
int8_t paletteLock = -1;

static const Motion MOTION_OFF = {0, SHAPE_SINE, 0, 3, 0, 1, 8, 0};
static const PresetSync SYNC_DEFAULT = {TIMING_TIME, 2, 0, 0, 0};
static const uint32_t SAVE_DELAY_MS = 3000;
static const uint32_t SAVE_LATEST_MS = 15000;  // a change waits at most this long, however busy it gets
static Preferences prefs;  // "beamled"
static Preferences looks;  // "looks"
static const char* LOOKS = "looks";
static bool dirty = false;
static uint32_t dirtyAt = 0, firstDirtyAt = 0;

void presetMapsDefault(PresetMaps& p) {
    for (SliderMap& m : p.m) m = sliderMapDefault();
}

void presetSetEffect(Preset& p, uint8_t effect) {
    if (effect >= NUM_EFFECTS) effect = 0;
    p.effect = effect;
    const EffectDef& e = EFFECTS[effect];
    for (int j = 0; j < MAXP; j++) p.p[j] = j < e.n ? e.params[j].def : 0;
}

void presetBodyDefault(PresetBody& b, const char* name) {
    b = PresetBody{};
    strlcpy(b.p.name, name, sizeof(b.p.name));
    presetSetEffect(b.p, 0);
    b.sync = SYNC_DEFAULT;
    for (Motion& m : b.motion) m = MOTION_OFF;
    presetMapsDefault(b.maps);
}

// The music's view of a preset: its own characters in PresetSync's old sparkle-colour byte (bit 7 =
// set), how far the music may move its sliders in Preset's old sparkle amount (-(1 + follow))
void bodySetCharacter(PresetBody& b, uint8_t bits) { b.sync.unusedSparkleColour = bits & 0x1F ? 0x80 | (bits & 0x1F) : 0; }
void bodySetFollow(PresetBody& b, float f) { b.p.unusedSparkle = -1.f - constrain(f, 0.f, 3.f); }

static void setPalette(int i, const char* name, std::initializer_list<uint32_t> cols) {
    Palette& p = palettes[i];
    strlcpy(p.name, name, sizeof(p.name));
    p.n = 0;
    for (uint32_t c : cols)
        if (p.n < PAL_MAX) p.c[p.n++] = CRGB(c);
    paletteEvenStops(p);
    for (uint8_t& m : p.mid) m = 128;
}

// Without saved palettes and factory ones: these
static void defaultPalettes() {
    setPalette(0, "Ocean", {0x001040, 0x0060a0, 0x00c0c0, 0x80ffe0});
    setPalette(1, "Sunset", {0x400010, 0xc02000, 0xff7000, 0xff3060, 0x600080});
    setPalette(2, "Fire", {0x200000, 0xc00000, 0xff6000, 0xffc020});
    setPalette(3, "Rainbow", {0xff0000, 0xffc000, 0x00ff40, 0x0040ff, 0xc000ff});
    paletteCount = 4;
    for (int k = 0; k < paletteCount; k++) paletteVibes[k] = musicVibeByName(palettes[k].name), paletteOrigin[k] = 0;
}

void layoutSanitize(Layout& l) {
    l.nx = constrain(l.nx, 1, MAX_X);
    l.ny = constrain(l.ny, 1, MAX_Y);
    if (l.nx * l.ny > MAX_LEDS) l.ny = MAX_LEDS / l.nx;
    if (!(l.length >= 0.05f && l.length <= 200)) l.length = cfg::CEILING_LENGTH;
    if (!(l.aspect >= 0.1f && l.aspect <= 500)) l.aspect = 19.1f;
    l.measured = l.measured ? 1 : 0;
    const int upr = (l.nx + 169) / 170;
    for (int b = 0; b < MAX_Y; b++) l.rowUni[b] = constrain(l.rowUni[b], 0, 32768 - upr);
}

void layoutFillUniverses(Layout& l, int from, int start) {
    const int upr = (l.nx + 169) / 170;
    for (int b = from < 0 ? 0 : from; b < MAX_Y; b++) {
        const int u = b == 0 ? start : l.rowUni[b - 1] + upr;
        l.rowUni[b] = constrain(u, 0, 32768 - upr);
    }
}

static void layoutDefaults() {
    layout.nx = cfg::CEILING_PIX;
    layout.ny = cfg::CEILING_ROWS;
    layout.length = cfg::CEILING_LENGTH;
    // Mean measured row spacing / LED spacing: (7.42 m / 14) / (5 m / 180)
    layout.aspect = 19.1f;
    layout.measured = 1;
    layoutFillUniverses(layout, 0, 0);  // row n at universe 2n
}

// The layout has its own key, so changing it never resets presets or palettes
void storeSaveLayout() {
    prefs.begin("beamled", false);
    prefs.putBytes("lay", &layout, sizeof(layout));
    prefs.putBytes("ord", rowOrder, sizeof(rowOrder));
    prefs.end();
}

static uint32_t saves = 0;  // since power-up
uint32_t storeSaves() { return saves; }
static uint32_t marks = 0;  // storeMarkDirty calls since power-up
uint32_t storeMarks() { return marks; }
int32_t storeDirtyMs() { return dirty ? (int32_t)(millis() - dirtyAt) : -1; }
static uint32_t saveFails = 0;  // writes NVS refused (full) since power-up, and the last one's key
static const char* saveFailKey = "";
uint32_t storeSaveFails() { return saveFails; }
const char* storeSaveFailKey() { return saveFailKey; }
static bool settingsFound = false;  // the output settings were in flash
bool storeSettingsFound() { return settingsFound; }

// Flash wears with every page NVS erases, and NVS erases a page each time a save fills one. So a
// save writes only what changed since the last: each part is fingerprinted, and a part with the
// same fingerprint is not written again. Selecting a preset then writes 12 bytes, not 3 KB.
enum SavePart { PART_SET, PART_LINK, PART_AUTO, PART_SPARK, PART_LEVELS, PART_FADE,
                PART_LIST, PART_PALS, PART_PVIBES, PART_LORIG, NUM_PARTS };
static uint32_t partPrint[NUM_PARTS];
static bool partKnown[NUM_PARTS];

static uint32_t fingerprint(const void* data, size_t len) {
    uint32_t h = 2166136261u ^ (uint32_t)len;  // FNV-1a
    for (size_t i = 0; i < len; i++) h = (h ^ ((const uint8_t*)data)[i]) * 16777619u;
    return h;
}

// Writes the part unless it is what was written (or loaded) last. True when written.
static bool putPart(Preferences& pr, SavePart part, const char* key, const void* data, size_t len) {
    const uint32_t h = fingerprint(data, len);
    if (partKnown[part] && partPrint[part] == h) return false;
    if (pr.putBytes(key, data, len) != len) {  // NVS full: left as it was, tried again at the next save
        saveFails++;
        saveFailKey = key;
        Serial.printf("Settings: %s (%u bytes) not saved\n", key, (unsigned)len);
        return false;
    }
    partPrint[part] = h;
    partKnown[part] = true;
    return true;
}
static void knownAs(SavePart part, const void* data, size_t len) {
    partPrint[part] = fingerprint(data, len);
    partKnown[part] = true;
}

// ---- The preset index and cache

// What the list, Auto and Pick looks need of every preset, as saved
struct PresetInfo {
    char name[20];
    uint16_t id;        // its key: "p<id>"
    uint8_t effect;
    uint8_t palette;
    uint8_t character;  // PresetSync's character byte
    uint8_t origin;     // 0 = the user's own, k + 1 = factory preset k
    uint8_t inAuto;
    uint8_t fresh;      // added and not saved since: its first Save keeps a new name in place
};
static PresetInfo* info = nullptr;  // [MAX_PRESETS], from the heap
static const int MAX_IDS = 2 * MAX_PRESETS + 8;  // a new list is written beside the old one

struct ListEntry {  // "plist", one per preset in order
    uint16_t id;
    uint8_t origin;
    uint8_t inAuto;
};

struct Slot {
    int16_t id;       // -1: free
    uint32_t used;    // when last fetched
    PresetBody live;  // as it plays (edits included)
    PresetBody saved; // as in flash
};
static Slot* slots = nullptr;  // [PRESET_CACHE], from the heap
static uint32_t useClock = 0;
static PresetBody spare;  // what an index out of range gets

static uint32_t factoryMark = 0;
uint32_t storeFactoryMark() { return factoryMark; }
bool storeListsChanged() { return !factoryMark; }

static void infoFrom(PresetInfo& f, const PresetBody& b) {
    memcpy(f.name, b.p.name, sizeof(f.name));
    f.name[sizeof(f.name) - 1] = 0;
    f.effect = b.p.effect;
    f.palette = b.p.palette;
    f.character = b.sync.unusedSparkleColour;
}

static void bodySanitize(PresetBody& b) {
    Preset& p = b.p;
    p.name[sizeof(p.name) - 1] = 0;
    if (p.effect >= NUM_EFFECTS) presetSetEffect(p, 0);
    if (p.palette >= paletteCount) p.palette = 0;
    p.mirror &= 3;  // Mirror Y, Mirror X
    PresetSync& y = b.sync;
    if (y.timing > TIMING_BEATS) y.timing = TIMING_TIME;
    if (y.beatsExp > 6) y.beatsExp = 2;
    y.reverse = y.reverse ? 1 : 0;
    if (!(y.pulse >= 0 && y.pulse <= 1)) y.pulse = 0;
    for (Motion& mo : b.motion) {
        if (mo.target > EFFECTS[p.effect].n || (mo.inBeats != 2 && mo.shape >= NUM_SHAPES)) mo = MOTION_OFF;
        if (mo.inBeats > 2) mo.inBeats = 1;  // 2: by the music (beatsExp = its source)
        if (mo.beatsExp > (mo.inBeats == 2 ? MUSIC_SOURCES - 1 : 6)) mo.beatsExp = 3;
        if (!(mo.seconds >= (mo.inBeats == 2 ? 0.f : 0.25f) && mo.seconds <= 600)) mo.seconds = 8;
        if (!(mo.phase >= 0 && mo.phase <= 1)) mo.phase = 0;
        if (!isfinite(mo.from) || !isfinite(mo.to)) mo = MOTION_OFF;
    }
}

static void bodyKey(char* k, uint16_t id) { snprintf(k, 8, "p%u", (unsigned)id); }

// As in flash, unrepaired; false when it isn't there
static bool bodyRead(uint16_t id, PresetBody& b) {
    char k[8];
    bodyKey(k, id);
    bool ok = false;
    if (looks.begin(LOOKS, true)) {
        ok = looks.isKey(k) && looks.getBytesLength(k) == sizeof(PresetBody) && looks.getBytes(k, &b, sizeof(b)) == sizeof(b);
        looks.end();
    }
    return ok;
}

// The factory presets as loaded are changed: their mark goes
static void listsTouched() {
    if (!factoryMark) return;
    factoryMark = 0;
    looks.begin(LOOKS, false);
    looks.remove("fact");
    looks.end();
}

static bool bodyWrite(uint16_t id, const PresetBody& b) {
    char k[8];
    bodyKey(k, id);
    looks.begin(LOOKS, false);
    const bool ok = looks.putBytes(k, &b, sizeof(b)) == sizeof(b);
    looks.end();
    if (!ok) {
        saveFails++;
        saveFailKey = "preset";
        Serial.printf("Settings: preset %s not saved\n", k);
    }
    listsTouched();
    return ok;
}

static void bodyRemove(uint16_t id) {
    char k[8];
    bodyKey(k, id);
    looks.begin(LOOKS, false);
    looks.remove(k);
    looks.end();
}

static Slot* findSlot(int i) {
    if (!slots || i < 0 || i >= presetCount) return nullptr;
    for (int k = 0; k < PRESET_CACHE; k++)
        if (slots[k].id == info[i].id) return &slots[k];
    return nullptr;
}

static bool sameBody(const PresetBody& a, const PresetBody& b) {
    const Preset &p = a.p, &q = b.p;
    if (p.effect != q.effect || p.palette != q.palette || p.mirror != q.mirror || p.unusedSparkle != q.unusedSparkle)
        return false;
    for (int j = 0; j < MAXP; j++)
        if (p.p[j] != q.p[j]) return false;
    if (strncmp(p.name, q.name, sizeof(p.name)) != 0) return false;  // a new name is an edit too
    const PresetSync &x = a.sync, &y = b.sync;
    if (x.timing != y.timing || x.beatsExp != y.beatsExp || x.reverse != y.reverse || x.pulse != y.pulse ||
        x.unusedSparkleColour != y.unusedSparkleColour)  // the preset's own characters
        return false;
    for (int m = 0; m < MOTIONS; m++) {
        const Motion &s = a.motion[m], &t = b.motion[m];
        if (s.target != t.target || (s.target && (s.shape != t.shape || s.inBeats != t.inBeats || s.beatsExp != t.beatsExp ||
                                                  s.from != t.from || s.to != t.to || s.seconds != t.seconds || s.phase != t.phase)))
            return false;
    }
    return memcmp(&a.steps, &b.steps, sizeof(Steps)) == 0 && memcmp(&a.maps, &b.maps, sizeof(PresetMaps)) == 0;
}

// The slot to load into: a free one, else the least recently used that isn't playing, being faded
// to or edited. With all of them edited, the oldest edits are dropped (said on the serial log).
static Slot* victim() {
    const int cur = settings.current, eng = engineCurrent();
    const int curId = cur >= 0 && cur < presetCount ? info[cur].id : -1;
    const int engId = eng >= 0 && eng < presetCount ? info[eng].id : -1;
    Slot *best = nullptr, *any = nullptr;
    for (int k = 0; k < PRESET_CACHE; k++) {
        Slot& s = slots[k];
        if (s.id < 0) return &s;
        if (s.id == curId || s.id == engId) continue;
        if (!any || s.used < any->used) any = &s;
        if (!sameBody(s.live, s.saved)) continue;
        if (!best || s.used < best->used) best = &s;
    }
    if (best) return best;
    Serial.printf("Presets: more than %d with unsaved edits; the oldest edits are dropped\n", PRESET_CACHE - 2);
    return any ? any : &slots[0];
}

static Slot& slotFor(int i) {
    if (Slot* s = findSlot(i)) {
        s->used = ++useClock;
        return *s;
    }
    Slot& s = *victim();
    s.id = info[i].id;
    s.used = ++useClock;
    if (bodyRead(s.id, s.saved)) bodySanitize(s.saved);
    else presetBodyDefault(s.saved, info[i].name);
    s.live = s.saved;
    return s;
}

PresetBody& presetBody(int i) {
    if (!info || !slots || i < 0 || i >= presetCount) return spare;
    return slotFor(i).live;
}

bool presetCached(int i) { return findSlot(i) != nullptr; }

void presetPeek(int i, PresetBody& out) {
    if (i < 0 || i >= presetCount) { presetBodyDefault(out, "Preset"); return; }
    if (Slot* s = findSlot(i)) { out = s->live; return; }
    if (bodyRead(info[i].id, out)) bodySanitize(out);
    else presetBodyDefault(out, info[i].name);
}

const char* presetName(int i) {
    if (i < 0 || i >= presetCount) return "";
    const Slot* s = findSlot(i);
    return s ? s->live.p.name : info[i].name;
}

uint8_t presetEffectOf(int i) {
    if (i < 0 || i >= presetCount) return 0;
    const Slot* s = findSlot(i);
    return s ? s->live.p.effect : info[i].effect;
}

bool presetInAuto(int i) { return i >= 0 && i < presetCount && info[i].inAuto; }
void presetSetInAuto(int i, bool on) {
    if (i < 0 || i >= presetCount) return;
    info[i].inAuto = on ? 1 : 0;
    storeMarkDirty();  // the list, with the next save
}
uint8_t presetOriginOf(int i) { return i >= 0 && i < presetCount ? info[i].origin : 0; }
bool presetFresh(int i) { return i >= 0 && i < presetCount && info[i].fresh; }

// ---- Saving

static int buildList(ListEntry* l) {
    for (int i = 0; i < presetCount; i++) l[i] = {info[i].id, info[i].origin, info[i].inAuto};
    return presetCount;
}

// The list and the palettes, as far as they changed
static void saveLists() {
    if (!info || !palettes) return;
    ListEntry* l = (ListEntry*)malloc(MAX_PRESETS * sizeof(ListEntry));  // 1 KB: not on the web task's stack
    if (!l) {
        saveFails++;
        saveFailKey = "plist";
        return;
    }
    const int n = buildList(l);
    looks.begin(LOOKS, false);
    bool wrote = putPart(looks, PART_LIST, "plist", l, n * sizeof(ListEntry));
    free(l);
    wrote |= putPart(looks, PART_PALS, "pals", palettes, paletteCount * sizeof(Palette));
    wrote |= putPart(looks, PART_PVIBES, "pvibes", paletteVibes, paletteCount * sizeof(uint16_t));
    wrote |= putPart(looks, PART_LORIG, "lorig", paletteOrigin, paletteCount);
    looks.end();
    if (wrote) listsTouched();
}

static void save() {
    saves++;
    prefs.begin("beamled", false);
    putPart(prefs, PART_SET, "set", &settings, sizeof(settings));
    putPart(prefs, PART_LINK, "link", &linkSettings, sizeof(linkSettings));
    putPart(prefs, PART_AUTO, "auto", &autoSettings, sizeof(autoSettings));
    putPart(prefs, PART_SPARK, "spark", &sparkleSettings, sizeof(sparkleSettings));
    putPart(prefs, PART_LEVELS, "lvl", &levels, sizeof(levels));
    putPart(prefs, PART_FADE, "fade", &switchFadeBeats, sizeof(switchFadeBeats));
    prefs.end();
    saveLists();
    Serial.println("Settings saved");
}

void storeSaveNow() { save(); }

// ---- Loading

// The presets' keys under "beamled" from before they moved to "looks" (their own presets file is
// loaded again through the page): removed
static const char* const OLD_KEYS[] = {"pres", "syncs", "mots", "steps", "smap", "palsm", "pvibes", "porig", "lorig",
                                       "pord", "pal", "pals", "pals7", "pre", "sync", "pscheme", "pvibe", "ver"};

bool storeLoad() {
    if (!palettes) palettes = (Palette*)calloc(MAX_PALETTES, sizeof(Palette));
    if (!info) info = (PresetInfo*)calloc(MAX_PRESETS, sizeof(PresetInfo));
    if (!slots) slots = (Slot*)calloc(PRESET_CACHE, sizeof(Slot));
    for (int k = 0; k < PRESET_CACHE; k++) slots[k].id = -1;
    presetBodyDefault(spare, "Preset");

    // Settings, each under its own key: a missing or older one falls back to its default on its own
    settings.brightness = 160;
    settings.current = 0;
    settings.gamma = 2.2f;
    settings.target = (uint32_t)IPAddress(cfg::DEFAULT_TARGET[0], cfg::DEFAULT_TARGET[1], cfg::DEFAULT_TARGET[2], cfg::DEFAULT_TARGET[3]);
    layoutDefaults();
    linkSettings = {0, 120, 20};
    autoSettings = {0, 1, 3, 0, 60, 0};  // off; every 8 bars, or 60 s
    sparkleSettings = {0, 0, 0, 0, 1.2f};  // off
    levels = {255, 255};
    switchFadeBeats = SWITCH_FADE_DEFAULT;
    prefs.begin("beamled", false);
    auto get = [](const char* key, void* data, size_t len, int part) {
        if (!prefs.isKey(key) || prefs.getBytesLength(key) != len) return false;
        prefs.getBytes(key, data, len);
        if (part >= 0) knownAs((SavePart)part, data, len);
        return true;
    };
    settingsFound = get("set", &settings, sizeof(settings), PART_SET);
    get("lay", &layout, sizeof(layout), -1);
    get("ord", rowOrder, sizeof(rowOrder), -1);
    get("link", &linkSettings, sizeof(linkSettings), PART_LINK);
    get("auto", &autoSettings, sizeof(autoSettings), PART_AUTO);
    if (!get("spark", &sparkleSettings, sizeof(sparkleSettings), PART_SPARK) && prefs.isKey("spark"))
        prefs.getBytes("spark", &sparkleSettings, min(prefs.getBytesLength("spark"), sizeof(sparkleSettings)));  // shorter, from before
    get("lvl", &levels, sizeof(levels), PART_LEVELS);
    get("fade", &switchFadeBeats, sizeof(switchFadeBeats), PART_FADE);
    for (const char* k : OLD_KEYS)
        if (prefs.isKey(k)) prefs.remove(k);
    prefs.end();
    for (uint8_t& o : rowOrder)
        if (o >= NUM_ORDERS) o = 0;
    if (!(settings.gamma >= 1 && settings.gamma <= 3)) settings.gamma = 2.2f;
    if (!(switchFadeBeats >= 0 && switchFadeBeats <= SWITCH_FADE_MAX)) switchFadeBeats = SWITCH_FADE_DEFAULT;
    layoutSanitize(layout);
    linkSettings.enabled = linkSettings.enabled ? 1 : 0;
    if (!(linkSettings.bpm >= 20 && linkSettings.bpm <= 999)) linkSettings.bpm = 120;
    if (!(linkSettings.latencyMs >= 0 && linkSettings.latencyMs <= 500)) linkSettings.latencyMs = 20;
    autoSettings.enabled = autoSettings.enabled ? 1 : 0;
    autoSettings.inBars = autoSettings.inBars ? 1 : 0;
    autoSettings.shuffle = autoSettings.shuffle ? 1 : 0;
    if (autoSettings.barsExp < -2 || autoSettings.barsExp > 6) autoSettings.barsExp = 3;
    if (!(autoSettings.seconds >= 1 && autoSettings.seconds <= 3600)) autoSettings.seconds = 60;
    if (!(sparkleSettings.amount >= 0 && sparkleSettings.amount <= 1)) sparkleSettings.amount = 0;
    if ((sparkleSettings.beat & SPARKLE_GRID) > 6 || (sparkleSettings.beat & ~(SPARKLE_GRID | SPARKLE_BURST | SPARKLE_THROUGH)))
        sparkleSettings.beat = 0;
    if (!(sparkleSettings.colourStep >= 0 && sparkleSettings.colourStep <= 1)) sparkleSettings.colourStep = 0;
    if (!(sparkleSettings.life >= 0.2f && sparkleSettings.life <= 5)) sparkleSettings.life = 1.2f;

    // The lists
    defaultPalettes();
    presetCount = 0;
    factoryMark = 0;
    ListEntry l[MAX_PRESETS];
    int n = 0;
    bool ok = false;
    if (looks.begin(LOOKS, true)) {
        const size_t ll = looks.isKey("plist") ? looks.getBytesLength("plist") : 0;
        const size_t pl = looks.isKey("pals") ? looks.getBytesLength("pals") : 0;
        ok = ll >= sizeof(ListEntry) && ll % sizeof(ListEntry) == 0 && ll / sizeof(ListEntry) <= MAX_PRESETS &&
             pl >= sizeof(Palette) && pl % sizeof(Palette) == 0 && pl / sizeof(Palette) <= MAX_PALETTES;
        if (ok) {
            n = ll / sizeof(ListEntry);
            looks.getBytes("plist", l, ll);
            knownAs(PART_LIST, l, ll);
            paletteCount = pl / sizeof(Palette);
            looks.getBytes("pals", palettes, pl);
            knownAs(PART_PALS, palettes, pl);
            const size_t vl = paletteCount * sizeof(uint16_t);
            if (looks.isKey("pvibes") && looks.getBytesLength("pvibes") == vl) {
                looks.getBytes("pvibes", paletteVibes, vl);
                knownAs(PART_PVIBES, paletteVibes, vl);
            } else {
                for (int k = 0; k < paletteCount; k++) paletteVibes[k] = musicVibeByName(palettes[k].name);
            }
            memset(paletteOrigin, 0, sizeof(paletteOrigin));
            if (looks.isKey("lorig") && looks.getBytesLength("lorig") == (size_t)paletteCount) {
                looks.getBytes("lorig", paletteOrigin, paletteCount);
                knownAs(PART_LORIG, paletteOrigin, paletteCount);
            }
            factoryMark = looks.getUInt("fact", 0);
        }
        looks.end();
    }
    for (int k = 0; k < paletteCount; k++) {
        Palette& p = palettes[k];
        p.name[sizeof(p.name) - 1] = 0;
        p.n = constrain(p.n, 2, PAL_MAX);
        paletteSanitizeStops(p);
        paletteSanitizeMids(p);
        paletteVibes[k] &= MUSIC_VIBE_ALL;
    }
    if (sparkleSettings.colour > 1 + paletteCount) sparkleSettings.colour = 0;
    if (!ok) return false;

    // The index, from each preset (a missing one: a plain preset of that number)
    presetCount = n;
    for (int i = 0; i < n; i++) {
        PresetInfo& f = info[i];
        f = {};
        f.id = l[i].id;
        f.origin = l[i].origin;
        f.inAuto = l[i].inAuto ? 1 : 0;
        PresetBody b;
        if (bodyRead(f.id, b)) bodySanitize(b);
        else {
            char name[20];
            snprintf(name, sizeof(name), "Preset %d", i + 1);
            presetBodyDefault(b, name);
        }
        infoFrom(f, b);
    }
    if (settings.current >= presetCount) settings.current = 0;

    // Presets no list names (a load or a change cut short): removed
    char orphan[16][8];
    int no = 0;
    nvs_iterator_t it = nvs_entry_find("nvs", LOOKS, NVS_TYPE_BLOB);
    while (it) {
        nvs_entry_info_t e;
        nvs_entry_info(it, &e);
        it = nvs_entry_next(it);
        if (e.key[0] != 'p' || !isdigit((unsigned char)e.key[1])) continue;
        const int id = atoi(e.key + 1);
        bool listed = false;
        for (int i = 0; i < n && !listed; i++) listed = info[i].id == id;
        if (!listed && no < 16) strlcpy(orphan[no++], e.key, sizeof(orphan[0]));
    }
    nvs_release_iterator(it);
    if (no) {
        looks.begin(LOOKS, false);
        for (int k = 0; k < no; k++) looks.remove(orphan[k]);
        looks.end();
        Serial.printf("Presets: %d left over, removed\n", no);
    }
    return true;
}

void storeEnsureOne() {
    if (presetCount > 0) return;
    PresetBody b;
    presetBodyDefault(b, "Preset");
    presetAppend(b, 0, true);
}

// ---- Character and follow

uint8_t presetCharacter(int i) {
    if (i < 0 || i >= presetCount) return 0;
    const Slot* s = findSlot(i);
    const uint8_t v = s ? s->live.sync.unusedSparkleColour : info[i].character;
    return v & 0x80 ? v & 0x1F : 0;
}
void presetSetCharacter(int i, uint8_t bits) {
    if (i < 0 || i >= presetCount) return;
    bodySetCharacter(presetBody(i), bits);
}
float presetFollow(int i) {
    if (i < 0 || i >= presetCount) return 1.f;
    const float v = presets[i].unusedSparkle;
    return v < 0 ? constrain(-v - 1.f, 0.f, 3.f) : 1.f;
}
void presetSetFollow(int i, float f) {
    if (i < 0 || i >= presetCount) return;
    bodySetFollow(presetBody(i), f);
}

// ---- Save / Revert per preset

bool presetChanged(int i) {
    const Slot* s = findSlot(i);
    return s && !sameBody(s->live, s->saved);
}

void stepsDefault(Steps& s) {
    s = Steps{};
    for (int b = 0; b < SEQ_STEPS; b += 4)  // every third of the bars on every beat
        for (int k = 0; k < 3; k++) s.lane[k] |= 1u << b;
}

// A key no preset (or preset being loaded) has; -1 when none is left
static PresetInfo* staged = nullptr;  // [MAX_PRESETS] while a new list comes in
static int stagedCount = 0;
static int freeId() {
    uint8_t used[(MAX_IDS + 7) / 8] = {};
    for (int i = 0; i < presetCount; i++)
        if (info[i].id < MAX_IDS) used[info[i].id / 8] |= 1 << (info[i].id % 8);
    for (int i = 0; staged && i < stagedCount; i++)
        if (staged[i].id < MAX_IDS) used[staged[i].id / 8] |= 1 << (staged[i].id % 8);
    for (int id = 0; id < MAX_IDS; id++)
        if (!(used[id / 8] >> (id % 8) & 1)) return id;
    return -1;
}

int presetAppend(const PresetBody& b, uint8_t origin, bool inAuto) {
    if (!info || presetCount >= MAX_PRESETS) return -1;
    const int id = freeId();
    if (id < 0 || !bodyWrite(id, b)) return -1;
    const int i = presetCount++;
    PresetInfo& f = info[i];
    f = {};
    f.id = id;
    f.origin = origin;
    f.inAuto = inAuto ? 1 : 0;
    infoFrom(f, b);
    saveLists();
    return i;
}

void presetReplace(int i, const PresetBody& b) {
    if (i < 0 || i >= presetCount) return;
    bodyWrite(info[i].id, b);
    infoFrom(info[i], b);
    info[i].fresh = 0;
    if (Slot* s = findSlot(i)) s->live = s->saved = b;
}

// Save. With a new name, the edits become a new preset of that name (added at the end), and
// preset i goes back to what was saved: its index is returned. Otherwise i itself is saved.
// inPlace: always save i itself (the new name too).
int presetSave(int i, bool inPlace) {
    if (i < 0 || i >= presetCount) return -1;
    Slot& s = slotFor(i);
    if (!inPlace && !info[i].fresh && strncmp(s.live.p.name, s.saved.p.name, sizeof(s.live.p.name)) != 0) {
        const PresetBody b = s.live;  // what plays, edits and motions included
        const int k = presetAppend(b, 0, true);
        if (k < 0) return -1;
        presetRevert(i);
        return k;
    }
    s.saved = s.live;
    info[i].fresh = 0;
    infoFrom(info[i], s.saved);
    bodyWrite(info[i].id, s.saved);
    return i;
}

void presetSaveAll() {
    for (int i = 0; i < presetCount; i++)
        if (presetChanged(i)) presetSave(i, true);
}

void presetRevert(int i) {
    if (Slot* s = findSlot(i)) s->live = s->saved;
}

void presetChangeEffect(int i, uint8_t effect) {
    if (i < 0 || i >= presetCount) return;
    PresetBody& b = presetBody(i);
    presetSetEffect(b.p, effect);
    for (Motion& m : b.motion) m = MOTION_OFF;  // their sliders are gone
    presetMapsDefault(b.maps);  // so are their maps
    if (EFFECTS[b.p.effect].steps) {  // a drum machine: in Beats (8 per pattern, so 1/16 steps)
        b.sync.timing = TIMING_BEATS;
        b.sync.beatsExp = 3;
        bool any = false;  // an empty pattern does nothing: start with a flash on every beat
        for (uint32_t l : b.steps.lane) any |= l != 0;
        if (!any) stepsDefault(b.steps);
    }
}

// A new name is an edit: saved with Save (as a new preset), dropped with Revert
void presetRename(int i, const char* name) {
    if (i < 0 || i >= presetCount) return;
    strlcpy(presets[i].name, name, sizeof(presets[i].name));
}

const char* presetSavedName(int i) {
    if (i < 0 || i >= presetCount) return "";
    const Slot* s = findSlot(i);
    return s ? s->saved.p.name : info[i].name;
}

// Adds a copy of preset `from` (as it plays) after the last one. Returns its index, or -1 when full.
int presetAdd(int from) {
    if (presetCount >= MAX_PRESETS) return -1;
    if (from < 0 || from >= presetCount) from = settings.current;
    PresetBody b = presetBody(from);
    char name[sizeof(b.p.name)];
    snprintf(name, sizeof(name), "%.14s copy", b.p.name);
    strlcpy(b.p.name, name, sizeof(b.p.name));
    const int i = presetAppend(b, 0, true);  // a copy is the user's own, in Auto
    if (i >= 0) info[i].fresh = 1;
    return i;
}

// Removes preset i; the last one stays.
bool presetDelete(int i) {
    if (presetCount <= 1 || i < 0 || i >= presetCount) return false;
    const uint16_t id = info[i].id;
    if (Slot* s = findSlot(i)) s->id = -1;
    for (int k = i; k < presetCount - 1; k++) info[k] = info[k + 1];
    presetCount--;
    saveLists();
    bodyRemove(id);
    return true;
}

// Moves preset `from` to position `to`, shifting the ones between.
bool presetMove(int from, int to) {
    if (from < 0 || from >= presetCount || to < 0 || to >= presetCount || from == to) return false;
    const PresetInfo f = info[from];
    const int d = to > from ? 1 : -1;
    for (int k = from; k != to; k += d) info[k] = info[k + d];
    info[to] = f;
    saveLists();
    return true;
}

// ---- A whole new list

void presetsStageAbort() {
    if (!staged) return;
    for (int i = 0; i < stagedCount; i++) bodyRemove(staged[i].id);
    free(staged);
    staged = nullptr;
    stagedCount = 0;
}

bool presetsStageBegin() {
    presetsStageAbort();
    staged = (PresetInfo*)calloc(MAX_PRESETS, sizeof(PresetInfo));
    stagedCount = 0;
    return staged != nullptr;
}

bool presetsStageAdd(const PresetBody& b, uint8_t origin, bool inAuto) {
    if (!staged || stagedCount >= MAX_PRESETS) return false;
    const int id = freeId();
    if (id < 0) return false;
    // (written before the list counts it: a body cut off by a power cut is removed at the next start)
    char k[8];
    bodyKey(k, id);
    looks.begin(LOOKS, false);
    const bool ok = looks.putBytes(k, &b, sizeof(b)) == sizeof(b);
    looks.end();
    if (!ok) {
        saveFails++;
        saveFailKey = "preset";
        return false;
    }
    PresetInfo& f = staged[stagedCount++];
    f = {};
    f.id = id;
    f.origin = origin;
    f.inAuto = inAuto ? 1 : 0;
    infoFrom(f, b);
    return true;
}

bool presetsStageCommit(const Palette* pals, const uint16_t* vibes, const uint8_t* origins, int n, uint32_t mark) {
    if (!staged || !stagedCount || n < 1) return false;
    uint16_t old[MAX_PRESETS];
    const int oldCount = presetCount;
    for (int i = 0; i < oldCount; i++) old[i] = info[i].id;
    memcpy(info, staged, stagedCount * sizeof(PresetInfo));
    presetCount = stagedCount;
    free(staged);
    staged = nullptr;
    stagedCount = 0;
    for (int k = 0; k < PRESET_CACHE; k++) slots[k].id = -1;
    paletteCount = min(n, MAX_PALETTES);
    memcpy(palettes, pals, paletteCount * sizeof(Palette));
    memcpy(paletteVibes, vibes, paletteCount * sizeof(uint16_t));
    memcpy(paletteOrigin, origins, paletteCount);
    if (settings.current >= presetCount) settings.current = 0;
    if (paletteLock >= paletteCount) paletteLock = -1;
    if (sparkleSettings.colour > 1 + paletteCount) sparkleSettings.colour = 0;
    const uint32_t fails = saveFails;
    factoryMark = 0;
    saveLists();  // the new list first: the old presets go only once it is in flash
    if (saveFails != fails) return false;
    looks.begin(LOOKS, false);
    for (int i = 0; i < oldCount; i++) {
        char k[8];
        bodyKey(k, old[i]);
        looks.remove(k);
    }
    if (mark) looks.putUInt("fact", mark);
    looks.end();
    factoryMark = mark;
    storeMarkDirty();
    return true;
}

// ---- Motion shapes: phase 0..1 is one there-and-back; 0 at From, 1 at To

static float bounceOut(float t) {
    const float n = 7.5625f, d = 2.75f;
    if (t < 1 / d) return n * t * t;
    if (t < 2 / d) { t -= 1.5f / d; return n * t * t + 0.75f; }
    if (t < 2.5f / d) { t -= 2.25f / d; return n * t * t + 0.9375f; }
    t -= 2.625f / d;
    return n * t * t + 0.984375f;
}

static float easeInOut(float x) { return x < 0.5f ? 4 * x * x * x : 1 - powf(-2 * x + 2, 3) * 0.5f; }

// Random: a value 0..1 for half-cycle n, the same everywhere (the page has this hash too)
static float randomAt(uint32_t n, int m) {
    uint32_t x = n * 2654435761u + (uint32_t)m * 40503u + 12345u;
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return (x >> 8) / 16777216.f;
}

float motionShape(uint8_t shape, float ph, uint32_t cycle, int m) {
    ph -= floorf(ph);
    if (shape == SHAPE_MINMAX) return ph < 0.5f ? 0.f : 1.f;  // From, then To: no transition
    if (shape == SHAPE_RANDOM) {  // to a new random value each half cycle, eased
        const uint32_t n = cycle * 2 + (ph < 0.5f ? 0 : 1);
        const float a = randomAt(n - 1, m), b = randomAt(n, m), u = ph < 0.5f ? ph * 2 : ph * 2 - 1;
        return a + (b - a) * easeInOut(u);
    }
    if (shape == SHAPE_JUMP)  // Random's values, but jumped to at once and held for each half cycle
        return randomAt(cycle * 2 + (ph < 0.5f ? 0 : 1), m);
    if (shape == SHAPE_SINE) return 0.5f - 0.5f * cosf(6.2831853f * ph);
    // Steadily From to To over the whole period, then straight back to From: on an Angle from -180 to
    // 180 a turn that never stops (the jump lands on the same direction)
    if (shape == SHAPE_SAW) return ph;
    // From at the start, settling towards To (most of the way by a third of the period), then
    // straight back: a beat pulse over one beat (the same in LaserNode)
    if (shape == SHAPE_PULSE) return (1 - expf(-4 * ph)) / (1 - expf(-4.f));
    if (shape == SHAPE_BOUNCE) return ph < 0.5f ? bounceOut(2 * ph) : 1 - bounceOut(2 * ph - 1);
    const float x = ph < 0.5f ? 2 * ph : 2 - 2 * ph;  // there, then back
    switch (shape) {
        case SHAPE_LINEAR: return x;
        case SHAPE_EASE: return easeInOut(x);
        case SHAPE_HOLD: return easeInOut(constrain((x - 0.15f) / 0.7f, 0.f, 1.f));  // rests at both ends
        case SHAPE_OVERSHOOT: {  // a little past each end before settling
            const float c = 1.70158f * 1.525f;
            return x < 0.5f ? (4 * x * x * ((c + 1) * 2 * x - c)) * 0.5f
                            : ((2 * x - 2) * (2 * x - 2) * ((c + 1) * (2 * x - 2) + c) + 2) * 0.5f;
        }
    }
    return x;
}

// ---- The palette list

// Adds a copy of palette `from` at the end. Its index, or -1 when full.
int paletteAdd(int from) {
    if (paletteCount >= MAX_PALETTES) return -1;
    if (from < 0 || from >= paletteCount) from = 0;
    const int k = paletteCount++;
    palettes[k] = palettes[from];
    paletteVibes[k] = paletteVibes[from];
    paletteOrigin[k] = 0;  // a copy is the user's own
    char name[sizeof(palettes[k].name)];
    snprintf(name, sizeof(name), "%.10s copy", palettes[from].name);
    strlcpy(palettes[k].name, name, sizeof(palettes[k].name));
    storeMarkDirty();
    return k;
}

// Removes palette k; the last one stays. Presets that used it take the first palette, and the
// numbers of the palettes after it move down by one (in the saved presets too).
bool paletteDelete(int k) {
    if (paletteCount <= 1 || k < 0 || k >= paletteCount) return false;
    for (int j = k; j < paletteCount - 1; j++)
        palettes[j] = palettes[j + 1], paletteVibes[j] = paletteVibes[j + 1], paletteOrigin[j] = paletteOrigin[j + 1];
    paletteCount--;
    paletteOrigin[paletteCount] = 0;
    auto fix = [&](uint8_t& p) {
        if (p == k) p = 0;
        else if (p > k) p--;
    };
    for (int i = 0; i < presetCount; i++) {
        Slot* s = findSlot(i);
        if (s) fix(s->live.p.palette);
        if (info[i].palette < k) continue;  // as saved: unaffected
        PresetBody b;
        if (s) b = s->saved;
        else if (!bodyRead(info[i].id, b)) continue;
        fix(b.p.palette);
        bodyWrite(info[i].id, b);
        info[i].palette = b.p.palette;
        if (s) s->saved = b;
    }
    if (paletteLock == k) paletteLock = -1;  // its palette is gone: each preset's own again
    else if (paletteLock > k) paletteLock--;
    uint8_t& sc = sparkleSettings.colour;  // 2 + k: that palette
    if (sc >= 2 && sc - 2 == k) sc = 2;
    else if (sc >= 2 && sc - 2 > k) sc--;
    storeMarkDirty();
    return true;
}

void storeMarkDirty() {
    marks++;
    if (!dirty) firstDirtyAt = millis();
    dirty = true;
    dirtyAt = millis();
}

void storePoll() {
    // A few seconds after the last change, but never later than SAVE_LATEST_MS after the first
    if (dirty && (millis() - dirtyAt >= SAVE_DELAY_MS || millis() - firstDirtyAt >= SAVE_LATEST_MS)) {
        dirty = false;
        save();
    }
}
