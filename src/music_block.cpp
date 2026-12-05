// SHARED: the same, byte for byte, in every box's firmware. See music_block.h.
#include "music_block.h"

#include <ctype.h>
#include <string.h>

#include <IPAddress.h>
#include <Preferences.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <math.h>

MusicSettings musicSettings;

static constexpr uint16_t SACN_PORT = 5568;
static constexpr uint32_t FRESH_MS = 1000;
static constexpr uint8_t CLOCK_VALID = 0x40, PRESENT = 0x80;
static constexpr size_t PACKET_MAX = 126 + 512;
static constexpr uint8_t EVENT_DROP = 1, EVENT_STOP = 3;

static const char* nvsNs = "music";
static int sock = -1;
static uint16_t joined = 0;     // the universe whose multicast group the socket is in (0: none)
static uint8_t* buf = nullptr;  // from the heap
static uint8_t block[MUSIC_CHANNELS];
static uint32_t rxMs = 0, rxUs = 0, packets = 0, source = 0;
static bool have = false;
static uint8_t lastSeq = 0;
static String problem;

// The clock: a beat count of our own that follows the block's beat in the bar
static bool active = false;
static double localBeat = 0;

// From the packets: when each drum last hit (micros), and the events
static uint32_t hitUs[3] = {0, 0, 0};  // kick, snare, hat
static bool hitSeen[3] = {false, false, false};
static bool countKnown = false;
static uint8_t lastCount = 0;
static bool dropPending = false, stopPending = false;
static uint32_t dropUs = 0;   // the last drop (for the Drop source, hits or not)
static uint32_t stopUs = 0;   // the last one-bar stop (for the Stop source)
static bool stopSeen = false;
static uint8_t ownGroup = MUSIC_GROUP_LED;
static bool dropSeen = false;

// This frame
static float intensity = 0.5f, levelNow = 1.f, flashNow = 0.f;
static uint32_t flashUs = 0;
static bool flashing = false;
static double stopUntil = -1;  // beat count where a stop's blackout ends (the next bar line)
// Avg volume: the Volume over the last 5 seconds, 10 samples a second (volumeAverage)
static uint8_t volRing[50];
static uint16_t volSum = 0;
static uint8_t volAt = 0;
static float volDue = 0;
static const char* lastHit = "";
static uint8_t character = 0;

// ---------------------------------------------------------------- settings

void musicLoad(const char* nvsNamespace) {
    nvsNs = nvsNamespace;
    Preferences p;
    p.begin(nvsNs, true);
    const size_t len = p.isKey("music") ? p.getBytesLength("music") : 0;
    if (len >= 6 && len <= sizeof(musicSettings)) p.getBytes("music", &musicSettings, len);
    p.end();
    MusicSettings& s = musicSettings;
    s.enabled = s.enabled ? 1 : 0;
    s.universe = constrain(s.universe, 1, 63999);
    s.address = constrain(s.address, 1, 512 - MUSIC_CHANNELS + 1);
    if (!(s.depth >= 0 && s.depth <= 3)) s.depth = 1;
    s.pick = s.pick ? 1 : 0;
    if (!(s.accents >= 0 && s.accents <= 1)) s.accents = 0.4f;
    s.hits = s.hits ? 1 : 0;
    s.ignoreRoles = s.ignoreRoles ? 1 : 0;
    if (len < sizeof(musicSettings) || !(s.level.source == SM_OFF || s.level.source == SM_AUTO || s.level.source < MUSIC_SOURCES))
        s.level = SliderMap{SM_OFF, 0, 0, 255, 0, 0};
}

void musicSave() {
    Preferences p;
    p.begin(nvsNs, false);
    p.putBytes("music", &musicSettings, sizeof(musicSettings));
    p.end();
}

// ---------------------------------------------------------------- packets

static void groupOf(uint16_t universe, ip_mreq& m) {
    m.imr_multiaddr.s_addr = htonl((239u << 24) | (255u << 16) | universe);  // 239.255.hi.lo
    m.imr_interface.s_addr = htonl(INADDR_ANY);
}

static void leave() {
    if (sock >= 0 && joined) {
        ip_mreq m;
        groupOf(joined, m);
        setsockopt(sock, IPPROTO_IP, IP_DROP_MEMBERSHIP, &m, sizeof(m));
    }
    joined = 0;
}

static void openSocket() {
    if (!buf) buf = (uint8_t*)malloc(PACKET_MAX);
    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(SACN_PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    // Shared with any other sACN receiver on the box (that one must set it too); multicast
    // reaches both, unicast only one
    const int on = 1;
    if (sock >= 0) setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    if (!buf || sock < 0 || bind(sock, (sockaddr*)&a, sizeof(a)) < 0) {
        problem = "sACN port unavailable";
        if (sock >= 0) close(sock);
        sock = -1;
        return;
    }
    fcntl(sock, F_SETFL, O_NONBLOCK);
    Serial.printf("Music in: sACN on UDP %u (socket %d)\n", SACN_PORT, sock);
}

// One E1.31 data packet: true and the block taken when it is our universe
static bool take(const uint8_t* p, int len) {
    static const uint8_t ACN_ID[12] = {'A', 'S', 'C', '-', 'E', '1', '.', '1', '7', 0, 0, 0};
    if (len < 126 || memcmp(p + 4, ACN_ID, 12) != 0) return false;
    if (p[21] != 0x04 || p[43] != 0x02 || p[117] != 0x02) return false;  // root, framing, DMP vectors
    if (p[125] != 0) return false;                                     // DMX start code
    if (p[112] & 0x40) return false;                                    // stream terminated
    const uint16_t universe = p[113] << 8 | p[114];
    if (universe != musicSettings.universe) return false;
    const int count = (p[123] << 8 | p[124]) - 1;  // slots after the start code
    const int from = musicSettings.address - 1;
    const int got = count - from < MUSIC_CHANNELS ? count - from : MUSIC_CHANNELS;  // an older, shorter block: the rest 0
    if (got < MUSIC_CHANNELS_MIN || len < 126 + from + got) return false;
    const uint8_t seq = p[111];
    // Out of order (an older packet arriving late): skipped, as E1.31 says (-20 < diff <= 0)
    const int8_t diff = (int8_t)(seq - lastSeq);
    if (have && diff <= 0 && diff > -20) return false;
    lastSeq = seq;
    const uint8_t prevAccents = block[16];
    memcpy(block, p + 126 + from, got);
    if (got < MUSIC_CHANNELS) memset(block + got, 0, MUSIC_CHANNELS - got);
    // A drum's bit going on is its hit
    const uint32_t now = micros();
    for (int d = 0; d < 3; d++)
        if ((block[16] >> d & 1) && !(prevAccents >> d & 1)) hitUs[d] = now, hitSeen[d] = true;
    // A new event (channel 15 counts them): drops and stops are hits. The first block only
    // learns the count, so joining mid-track fires nothing.
    if (countKnown && block[14] != lastCount) {
        if (block[13] == EVENT_DROP) dropPending = true, dropUs = now, dropSeen = true;
        if (block[13] == EVENT_STOP) stopPending = true, stopUs = now, stopSeen = true;
    }
    lastCount = block[14];
    countKnown = true;
    return true;
}

void musicLoop(bool netUp) {
    if (!musicSettings.enabled) {
        if (sock >= 0) {
            leave();
            close(sock);
            sock = -1;
        }
        have = false;
        return;
    }
    if (!netUp) return;
    if (sock < 0) {
        static uint32_t tried = 0;
        if (tried && millis() - tried < 5000) return;
        tried = millis();
        openSocket();
        if (sock < 0) return;
        problem = "";
    }
    if (joined != musicSettings.universe) {
        leave();
        ip_mreq m;
        groupOf(musicSettings.universe, m);
        if (setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof(m)) == 0) {
            problem = "";
        } else {
            problem = "multicast join failed (unicast still works)";
        }
        joined = musicSettings.universe;  // either way: not tried again every pass
    }
    for (int k = 0; k < 8; k++) {  // a few at most per pass, so the frame isn't held up
        sockaddr_in from = {};
        socklen_t fl = sizeof(from);
        const int len = recvfrom(sock, buf, PACKET_MAX, 0, (sockaddr*)&from, &fl);
        if (len <= 0) break;
        if (!take(buf, len)) continue;
        rxMs = millis();
        rxUs = micros();
        packets++;
        source = from.sin_addr.s_addr;
        have = true;
    }
}

bool musicFresh() { return musicSettings.enabled && have && millis() - rxMs < FRESH_MS; }
bool musicAnalysed() { return musicFresh() && (block[10] & PRESENT); }
const uint8_t* musicBlock() { return block; }
float musicBpm() { return 60.f + block[0] / 2.f; }
uint32_t musicPackets() { return packets; }
uint32_t musicSource() { return source; }

// ---------------------------------------------------------------- the beat

bool musicClockActive() { return active; }

bool musicClock(double& beat, double& bpm, float dt, float aheadMs) {
    if (!musicFresh() || !(block[9] & CLOCK_VALID)) {
        active = false;  // the box's own clock carries on from the beat it had
        return false;
    }
    const double b = musicBpm();
    if (!active) localBeat = beat;  // start from where the box is, then pull into phase
    else localBeat += dt * b / 60.0;
    active = true;
    // Where the block says the music is in the bar, moved on by the packet's age and the latency
    const double ageS = (uint32_t)(micros() - rxUs) * 1e-6 + aheadMs * 1e-3;
    const double want = (block[2] % 4) + block[1] / 256.0 + ageS * b / 60.0;
    double err = fmod(want - fmod(localBeat, 4.0), 4.0);
    if (err < -2) err += 4;
    if (err >= 2) err -= 4;
    // Far off (a jump, a new track): straight there; close: pulled in gently, so no stutter
    localBeat += fabs(err) > 0.25 ? err : err * 0.1;
    beat = localBeat;
    bpm = b;
    return true;
}

// ---------------------------------------------------------------- this frame

int musicVibe() {
    if (!musicFresh() || block[8] == 0) return -1;
    return block[8] - 1;
}

static const struct {
    const char* name;
    uint8_t pos;
} VIBES[] = {{"Serene", 0},      {"Fresh", 16},  {"Warm", 32},  {"Euphoric", 64}, {"Energetic", 96},
             {"Intense", 128}, {"Moody", 160}, {"Dark", 192}, {"Dreamy", 224}};
static int ringDistance(int a, int b) {
    const int d = (a - b) & 255;
    return d > 128 ? 256 - d : d;
}

int musicVibeIndex(int pos) {
    int best = 0;
    for (int k = 1; k < MUSIC_VIBES; k++)
        if (ringDistance(pos, VIBES[k].pos) < ringDistance(pos, VIBES[best].pos)) best = k;
    return best;
}

const char* musicVibeName(int pos) { return pos < 0 ? "none" : VIBES[musicVibeIndex(pos)].name; }

int musicChooseVibe(int n) {
    if (n <= 0) return 0;
    const uint32_t h = (uint32_t)block[5] * 2246822519u ^ (uint32_t)block[8] * 3266489917u;
    return (int)((h >> 7) % (uint32_t)n);
}

bool musicVibeCovers(uint16_t s, int pos) { return s >> musicVibeIndex(pos) & 1; }

int musicVibeGap(uint16_t s, int pos) {
    if (musicVibeCovers(s, pos)) return 0;
    int best = 256;  // an empty set: never nearer than any other
    for (int k = 0; k < MUSIC_VIBES; k++)
        if (s >> k & 1 && ringDistance(pos, VIBES[k].pos) < best) best = ringDistance(pos, VIBES[k].pos);
    return best;
}

static bool inStretch(uint16_t s, int pos) {
    const int from = s & 255, to = s >> 8;
    return ((pos - from) & 255) <= ((to - from) & 255);
}

uint16_t musicVibeFromStretch(uint16_t s) {
    uint16_t set = 0;
    for (int k = 0; k < MUSIC_VIBES; k++)
        if (inStretch(s, VIBES[k].pos)) set |= 1 << k;
    if (set) return set;
    const int from = s & 255, len = ((s >> 8) - from) & 255;
    return 1 << musicVibeIndex((from + len / 2) & 255);
}

int musicVibePalette(int own, const uint16_t* st, int n) {
    const int v = musicVibe();
    if (v < 0 || !st || n <= 0) return own;
    if (own >= 0 && own < n && musicVibeCovers(st[own], v)) return own;
    int best = 256;
    for (int k = 0; k < n; k++) {
        const int g = musicVibeGap(st[k], v);
        if (g < best) best = g;
    }
    uint8_t cand[256];  // palette indices are bytes
    int nc = 0;
    for (int k = 0; k < n && nc < 256; k++)
        if (musicVibeGap(st[k], v) == best) cand[nc++] = k;
    return nc ? cand[musicChooseVibe(nc)] : own;
}

// The smallest stretch covering the marked positions: all but the longest unmarked run
static uint16_t covering(const bool* cov) {
    int bestLen = 0, bestStart = -1;
    for (int i = 0; i < 256; i++) {
        if (cov[i] || !cov[(i + 255) & 255]) continue;  // the start of an unmarked run
        int len = 0;
        while (len < 256 && !cov[(i + len) & 255]) len++;
        if (len > bestLen) bestLen = len, bestStart = i;
    }
    if (bestStart < 0) return 0xFF00;  // the whole ring
    const int from = (bestStart + bestLen) & 255, to = (bestStart + 255) & 255;
    return (uint16_t)(from | to << 8);
}

static void markArc(bool* cov, int from, int to) {
    for (int p = from;; p = (p + 1) & 255) {
        cov[p] = true;
        if (p == to) break;
    }
}

uint16_t musicVibeFromOld(uint16_t schemes, uint8_t tags) {
    // Scheme s and tag bit: the stretch it meant on the ring
    static const uint8_t SCHEME[9][2] = {{0, 0},    {32, 32},  {96, 128}, {160, 160}, {16, 96},
                                         {224, 0},  {0, 16},   {0, 0},    {64, 96}};
    static const struct {
        uint8_t bit, from, to;
    } TAG[] = {{1, 0, 0}, {2, 224, 16}, {4, 96, 96}, {8, 128, 128}, {128, 224, 0}};
    bool cov[256] = {};
    bool any = false;
    for (int s = 1; s <= 8; s++)
        if (schemes >> s & 1) markArc(cov, SCHEME[s][0], SCHEME[s][1]), any = true;
    for (const auto& t : TAG)
        if (tags & t.bit) markArc(cov, t.from, t.to), any = true;
    return any ? musicVibeFromStretch(covering(cov)) : MUSIC_VIBE_ALL;
}

uint16_t musicVibeByName(const char* name) {
    char n[24];
    int i = 0;
    for (; name && name[i] && i < (int)sizeof(n) - 1; i++) n[i] = (char)tolower((unsigned char)name[i]);
    n[i] = 0;
    static const struct {
        const char* word;
        uint8_t from, to;
    } RULES[] = {
        {"warm white", 0, 32}, {"strobe red", 128, 128}, {"gold rush", 32, 64}, {"laser show", 64, 96},
        {"electric", 16, 96},  {"neon", 64, 96},          {"acid", 96, 128},    {"sunset", 32, 64},
        {"forest", 0, 16},     {"fire", 96, 128},         {"red", 128, 128},    {"rainbow", 64, 96},
        {"aurora", 224, 16},   {"deep sea", 192, 224},    {"ocean", 224, 16},   {"embers", 128, 160},
        {"dusk", 160, 192},    {"evening", 192, 224},     {"candle", 0, 32},    {"beacon", 16, 64},
        {"ice", 224, 0},       {"sky", 16, 16},           {"cloud", 224, 0},    {"sparkle", 64, 96},
        {"rocket", 64, 96},    {"pogo", 64, 96},          {"black", 192, 192},  {"warm", 32, 32},
        {"cool", 16, 96},      {"white", 0, 0},
    };
    for (const auto& r : RULES)
        if (strstr(n, r.word)) return musicVibeFromStretch((uint16_t)(r.from | r.to << 8));
    return MUSIC_VIBE_ALL;
}

uint8_t musicRole(uint8_t group) {
    if (!musicFresh() || group > 2 || musicSettings.ignoreRoles) return MUSIC_ROLE_LEAD;
    return (block[9] >> (2 * group)) & 3;
}

float musicRoleLevel(uint8_t group) {
    static const float LEVEL[4] = {0.f, 0.35f, 0.7f, 1.f};
    return LEVEL[musicRole(group)];
}

const char* musicRoleName(uint8_t role) {
    static const char* const NAMES[4] = {"off", "ambient", "support", "lead"};
    return NAMES[role & 3];
}

float musicSource(int src, double beat) {
    if (src == 28) return musicFresh() && (block[9] & CLOCK_VALID) ? 1.f : 0.f;  // playing
    if (src == 29) return volSum / (50 * 255.f);  // avg volume
    if (src >= 2 && src <= 4) return musicDrum(src - 2);
    switch (src) {
        case 0: return musicIntensity();
        case 1: return musicBuild();
        case 5: return (float)(beat - floor(beat));
        case 6: { const double b = beat / 4; return (float)(b - floor(b)); }
        case 12: return musicFresh() && (block[9] & 0x80) ? 1.f : 0.f;  // fill-in (rekordbox)
        case 14: return musicFresh() ? block[6] / 255.f : 0.f;           // energy (rekordbox)
        case 15: return musicFresh() ? block[7] / 255.f : 0.f;           // next energy
        case 18: return musicFresh() ? fminf(1.f, fmaxf(0.f, (musicBpm() - 60.f) / 120.f)) : 0.f;
        case 20: case 21: case 22: case 23: return musicFresh() ? block[17 + (src - 20)] / 255.f : 0.f;
        default: break;
    }
    if (!musicAnalysed()) return 0.f;
    switch (src) {
        case 7: {  // the section's energy
            static const float SEC[5] = {0.f, 0.f, 1.f / 3, 2.f / 3, 1.f};
            const uint8_t s = block[10] & 7;
            return s <= 4 ? SEC[s] : 0.f;
        }
        case 8: {  // a value per event (count, channel 15) and phrase seed: every box the same
            uint32_t h = (uint32_t)block[14] * 2654435761u ^ (uint32_t)block[5] * 40503u;
            h ^= h >> 15;
            h *= 2246822519u;
            h ^= h >> 13;
            return (h & 0xFFFF) / 65535.f;
        }
        case 9: {  // the drop: full for a quarter beat, then down over a beat
            if (!dropSeen) return 0.f;
            const float beatS = 60.f / musicBpm();
            const float age = (uint32_t)(micros() - dropUs) * 1e-6f - 0.25f * beatS;
            return age <= 0 ? 1.f : age < beatS ? 1.f - age / beatS : 0.f;
        }
        case 10: {  // through the phrase: its beat (channel 3) and the beat's phase (2) over its length (4)
            const float beats = block[3] * 4.f;
            return beats > 0 ? fminf(1.f, (block[2] + block[1] / 256.f) / beats) : 0.f;
        }
        case 11: {  // rising over the 8 bars before the next event (channel 16: bars to it, 15 = 15 or more)
            if (!(block[15] >> 4)) return 0.f;
            const float inBar = ((block[2] % 4) + block[1] / 256.f) / 4.f;
            const float left = (block[15] & 15) - inBar;
            return left >= 8 ? 0.f : left <= 0 ? 1.f : 1.f - left / 8.f;
        }
        case 13: return (block[10] & 0x08) ? 1.f : 0.f;  // vocals
        case 16: return musicRoleLevel(ownGroup);
        case 17: return musicVibe() < 0 ? 0.f : musicVibe() / 255.f;
        case 19: {  // the stopped bar
            if (!stopSeen) return 0.f;
            const float age = (uint32_t)(micros() - stopUs) * 1e-6f;
            return age < 4 * 60.f / musicBpm() ? 1.f : 0.f;
        }
        default:
            if (src >= 20 && src <= 27) return block[17 + (src - 20)] / 255.f;  // 18-25: levels, stems
            return 0.f;
    }
}

void musicSetGroup(uint8_t group) { ownGroup = group; }

void musicTestHit(const char* kind) {
    if (!strcmp(kind, "drop")) dropPending = true;
    if (!strcmp(kind, "stop")) stopPending = true;
}

float musicIntensity() { return intensity; }
float musicBuild() { return musicAnalysed() ? block[12] / 255.f : 0.f; }
float musicLevel() { return levelNow; }
float musicFlash() { return flashNow; }

float musicDrum(int d) {
    static const float DECAY_S[3] = {0.14f, 0.10f, 0.05f};
    if (d < 0 || d > 2 || !hitSeen[d] || !musicAnalysed()) return 0.f;
    const float age = (uint32_t)(micros() - hitUs[d]) * 1e-6f;
    return age < 1.f ? expf(-age / DECAY_S[d]) : 0.f;
}
const char* musicLastHit() { return lastHit; }

bool musicPicking() { return musicSettings.pick && musicAnalysed() && (block[9] & CLOCK_VALID); }
uint8_t musicCharacter() { return character; }
uint32_t musicLookKey() { return character ? (uint32_t)character << 8 | block[5] : 0; }

const char* musicCharName(uint8_t c) {
    switch (c) {
        case MUSIC_CHAR_CALM: return "calm";
        case MUSIC_CHAR_FLOWING: return "flowing";
        case MUSIC_CHAR_BEAT: return "beat";
        case MUSIC_CHAR_BUILD: return "build";
        case MUSIC_CHAR_HIT: return "hit";
        default: return "-";
    }
}

int musicChoose(int n) {
    if (n <= 0) return 0;
    const uint32_t h = (uint32_t)block[5] * 2654435761u ^ (uint32_t)character * 40503u;
    return (int)(h % (uint32_t)n);
}

static void hitsOff() {
    dropPending = stopPending = false;
    stopUntil = -1;
    flashing = false;
    flashNow = 0.f;
}

// Avg volume: the Volume over the last 5 seconds, 10 samples a second (no music: 0)
static void volumeAverage(float dt) {
    for (volDue += dt; volDue >= 0.1f; volDue -= 0.1f) {
        const uint8_t v = musicFresh() && (block[9] & CLOCK_VALID) ? block[17] : 0;  // paused or stopped: silence
        volSum += v - volRing[volAt];
        volRing[volAt] = v;
        volAt = (volAt + 1) % 50;
    }
    if (volDue > 1) volDue = 0;
}
bool musicSourceWithoutMusic(int src) { return src == 28 || src == 29; }

void musicUpdate(float dt) {
    volumeAverage(dt);
    const bool analysed = musicAnalysed();
    // Intensity: the bar's target, followed over about half a second (it steps on bar lines)
    const float want = analysed ? block[11] / 255.f : 0.5f;
    intensity += (want - intensity) * (1.f - expf(-dt / 0.4f));
    // The look the section asks for; a build overrides it while it rises
    if (musicPicking()) {
        const uint8_t sec = block[10] & 7;
        const bool vocals = block[10] & 0x08;
        character = block[12] > 0 ? MUSIC_CHAR_BUILD
                  : sec == 1 ? MUSIC_CHAR_CALM
                  : sec == 2 ? MUSIC_CHAR_FLOWING
                  : sec == 3 ? (vocals ? MUSIC_CHAR_FLOWING : MUSIC_CHAR_BEAT)
                  : sec == 4 ? MUSIC_CHAR_BEAT
                  : MUSIC_CHAR_FLOWING;
    } else {
        character = 0;
    }
    if (!analysed || !active) {
        hitsOff();
        levelNow = 1.f;
        return;
    }
    const uint32_t now = micros();
    float L = 1.f;
    // Accents: full on a hit, dying away; the kick strongest. Between hits the look sits
    // `accents` lower, so a hit stands out.
    const float A = musicSettings.accents;
    if (A > 0) {
        static const float PEAK[3] = {1.f, 0.6f, 0.25f}, DECAY_S[3] = {0.14f, 0.10f, 0.05f};
        float env = 0;
        for (int d = 0; d < 3; d++) {
            if (!hitSeen[d]) continue;
            const float age = (uint32_t)(now - hitUs[d]) * 1e-6f;
            if (age < 1.f) env = fmaxf(env, PEAK[d] * expf(-age / DECAY_S[d]));
        }
        L *= 1.f - A + A * env;
    }
    // A build rises from 55% to full brightness
    if (block[12] > 0) L *= 0.55f + 0.45f * block[12] / 255.f;
    if (!musicSettings.hits) {
        hitsOff();
        levelNow = L;
        return;
    }
    // A stop: dark from now to the next bar line (the stop bar is the event's bar; a block that
    // arrives a little early still counts for the bar about to start)
    if (stopPending) {
        stopUntil = floor((localBeat + 0.5) / 4.0) * 4.0 + 4.0;
        stopPending = false;
        lastHit = "stop";
    }
    if (stopUntil >= 0) {
        if (localBeat < stopUntil) L = 0;
        else stopUntil = -1;  // slam back on the bar line
    }
    // A drop: a flash on the downbeat, full for a quarter beat, then gone over one beat
    if (dropPending) {
        flashUs = now;
        flashing = true;
        dropPending = false;
        stopUntil = -1;
        lastHit = "drop";
    }
    if (flashing) {
        const float beatS = 60.f / musicBpm();
        const float age = (uint32_t)(now - flashUs) * 1e-6f - 0.25f * beatS;
        flashNow = age <= 0 ? 1.f : age < beatS ? 1.f - age / beatS : 0.f;
        if (flashNow <= 0) flashing = false;
    }
    levelNow = L;
}

// ---------------------------------------------------------------- status

String musicStatusText() {
    if (!musicSettings.enabled) return "Disabled";
    String s = "sACN universe " + String(musicSettings.universe) + ", address " + String(musicSettings.address);
    if (problem.length()) s += " · " + problem;
    if (!have) return s + " · nothing received";
    if (!musicFresh()) return s + " · nothing for " + String((millis() - rxMs) / 1000) + " s";
    s += " · from " + IPAddress(source).toString();
    s += active ? " · following, " + String(musicBpm(), 1) + " BPM" : " · clock not valid (own beat)";
    if (!(block[10] & PRESENT)) return s + " · no audio analysis";
    s += " · intensity " + String((int)roundf(intensity * 100)) + "%";
    if (character) s += " · look: " + String(musicCharName(character));
    if (block[12] > 0) s += " · build " + String(block[12] * 100 / 255) + "%";
    if (*lastHit) s += " · last hit: " + String(lastHit);
    if (musicVibe() >= 0) s += " · vibe: " + String(musicVibeName(musicVibe()));
    return s;
}
