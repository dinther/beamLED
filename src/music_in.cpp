#include "music_in.h"

#include <IPAddress.h>
#include <Preferences.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <math.h>

#include "effects.h"
#include "link_clock.h"  // BeatTime
#include "net.h"
#include "store.h"

MusicSettings musicSettings;

static constexpr uint16_t SACN_PORT = 5568;
static constexpr uint32_t FRESH_MS = 1000;
static constexpr uint8_t CLOCK_VALID = 0x40;
static constexpr size_t PACKET_MAX = 126 + 512;

static int sock = -1;
static uint16_t joined = 0;   // the universe whose multicast group the socket is in (0: none)
static uint8_t* buf = nullptr;  // from the heap: static DRAM is full
static uint8_t block[MUSIC_CHANNELS];
static uint32_t rxMs = 0, rxUs = 0, packets = 0, source = 0;
static bool have = false;
static uint8_t lastSeq = 0;
static String problem;

// The clock: a beat count of our own that follows the block's beat in the bar
static bool active = false;
static double localBeat = 0;

void musicLoad() {
    Preferences p;
    p.begin("beamled", true);
    const size_t len = p.isKey("music") ? p.getBytesLength("music") : 0;
    if (len == sizeof(musicSettings) || len == 6 || len == 12)  // 6: before depth, 12: before pick
        p.getBytes("music", &musicSettings, len);
    p.end();
    musicSettings.enabled = musicSettings.enabled ? 1 : 0;
    musicSettings.universe = constrain(musicSettings.universe, 1, 63999);
    musicSettings.address = constrain(musicSettings.address, 1, 512 - MUSIC_CHANNELS + 1);
    if (!(musicSettings.depth >= 0 && musicSettings.depth <= 3)) musicSettings.depth = 1;
    musicSettings.pick = musicSettings.pick ? 1 : 0;
}

void musicSave() {
    Preferences p;
    p.begin("beamled", false);
    p.putBytes("music", &musicSettings, sizeof(musicSettings));
    p.end();
}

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
    const int count = (p[123] << 8 | p[124]) - 1;                       // slots after the start code
    const int from = musicSettings.address - 1;
    if (count < from + MUSIC_CHANNELS || len < 126 + from + MUSIC_CHANNELS) return false;
    const uint8_t seq = p[111];
    // Out of order (an older packet arriving late): skipped, as E1.31 says (-20 < diff <= 0)
    const int8_t diff = (int8_t)(seq - lastSeq);
    if (have && diff <= 0 && diff > -20) return false;
    lastSeq = seq;
    memcpy(block, p + 126 + from, MUSIC_CHANNELS);
    return true;
}

void musicLoop() {
    if (!musicSettings.enabled) {
        if (sock >= 0) {
            leave();
            close(sock);
            sock = -1;
        }
        have = false;
        return;
    }
    if (!netCanSend()) return;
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
            joined = musicSettings.universe;
            problem = "";
        } else {
            problem = "multicast join failed (unicast still works)";
            joined = musicSettings.universe;  // don't retry every pass
        }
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

bool musicFresh() { return have && millis() - rxMs < FRESH_MS; }
bool musicClockActive() { return active; }
const uint8_t* musicBlock() { return block; }
uint32_t musicPackets() { return packets; }
uint32_t musicSource() { return source; }

void musicClock(BeatTime& beat, float dt, float aheadMs) {
    const bool valid = musicSettings.enabled && musicFresh() && (block[9] & CLOCK_VALID);
    if (!valid) {
        active = false;  // the own clock (or Link) carries on from the beat it had
        return;
    }
    const double bpm = 60.0 + block[0] / 2.0;
    if (!active) localBeat = beat.beat;  // start from where the board is, then pull into phase
    else localBeat += dt * bpm / 60.0;
    active = true;
    // Where the block says the music is in the bar, moved on by the packet's age and the latency
    const double ageS = (uint32_t)(micros() - rxUs) * 1e-6 + aheadMs * 1e-3;
    const double want = (block[2] % 4) + block[1] / 256.0 + ageS * bpm / 60.0;
    double err = fmod(want - fmod(localBeat, 4.0), 4.0);
    if (err < -2) err += 4;
    if (err >= 2) err -= 4;
    // Far off (a jump, a new track): straight there; close: pulled in gently, so no stutter
    localBeat += fabs(err) > 0.25 ? err : err * 0.1;
    beat.bpm = bpm;
    beat.beat = localBeat;
    beat.quantum = 4;
    beat.phase = fmod(localBeat, 4.0);
    if (beat.phase < 0) beat.phase += 4;
}

static float intensity = 0.5f;
float musicIntensity() { return intensity; }
// What the last frame's sliders were moved to, for the page (written by the render loop)
static float drivenVal[MAXP];
static uint32_t drivenMask = 0;
static int drivenEffect = -1;
uint32_t musicDriven(int& effect, float* out) {
    effect = drivenEffect;
    memcpy(out, drivenVal, sizeof(drivenVal));
    return drivenMask;
}

void musicDrive(int e, const EffectDef& def, float* pp, bool beatsTiming, float dt) {
    // The bar's intensity target, followed over about half a second (it steps on bar lines)
    const bool analysed = musicSettings.enabled && musicFresh() && (block[10] & 0x80);
    const float want = analysed ? block[11] / 255.f : 0.5f;
    intensity += (want - intensity) * (1.f - expf(-dt / 0.4f));
    const float x = (intensity - 0.5f) * musicSettings.depth;  // -0.5 (quietest) .. 0.5 (fullest)
    drivenEffect = e;
    uint32_t mask = 0;
    if (fabsf(x) < 1e-4f) {
        drivenMask = 0;
        return;
    }
    for (int j = 0; j < def.n; j++) {
        const ParamDef& d = def.params[j];
        const float span = d.max - d.min;
        float v = pp[j];
        switch (effectsParamRole(e, j)) {
            case ROLE_SPEED:  // a quarter as fast in the quietest bars, four times in the fullest
                if (beatsTiming && j == def.speedParam) continue;
                v *= exp2f(4.f * x);
                break;
            case ROLE_CONTRAST: v += x * span; break;            // harder gaps when full
            case ROLE_SOFTNESS: v -= x * span; break;            // crisper when full, hazy when quiet
            case ROLE_BACKGROUND: v -= x * span * 0.6f; break;   // a glow when quiet, black when full
            default: continue;
        }
        // Speed may go past the slider's own range (up to 4 times its ends): the music needs more
        // room than a hand-set slider; the rest stay inside their sliders
        if (effectsParamRole(e, j) == ROLE_SPEED)
            pp[j] = constrain(v, d.min < 0 ? d.min * 4 : d.min, d.max > 0 ? d.max * 4 : d.max);
        else
            pp[j] = constrain(v, d.min, d.max);
        drivenVal[j] = pp[j];
        mask |= 1u << j;
    }
    drivenMask = mask;
}

// ---------------------------------------------------------------- the look

static uint8_t wantChar = 0;  // the character the music asks for now (0: not picking)
static int pickedFrom = -1;   // how many presets had it (for the status)
static uint32_t lastKey = 0xFFFFFFFF;

static const char* charName(uint8_t c) {
    switch (c) {
        case CHAR_CALM: return "calm";
        case CHAR_FLOWING: return "flowing";
        case CHAR_BEAT: return "beat";
        case CHAR_BUILD: return "build";
        case CHAR_HIT: return "hit";
        default: return "-";
    }
}

bool musicPicking() {
    return musicSettings.enabled && musicSettings.pick && musicFresh() && (block[10] & 0x80) &&
           (block[9] & CLOCK_VALID);
}

int musicPick(int current) {
    if (!musicPicking()) {
        wantChar = 0;
        lastKey = 0xFFFFFFFF;
        return -1;
    }
    // The section's character; a build overrides it while it rises
    const uint8_t sec = block[10] & 7;
    const bool vocals = block[10] & 0x08, build = block[12] > 0;
    const uint8_t c = build ? CHAR_BUILD
                    : sec == 1 ? CHAR_CALM
                    : sec == 2 ? CHAR_FLOWING
                    : sec == 3 ? (vocals ? CHAR_FLOWING : CHAR_BEAT)
                    : sec == 4 ? CHAR_BEAT
                    : CHAR_FLOWING;
    wantChar = c;
    // A new pick only on a new character or a new phrase (the seed, channel 6)
    const uint32_t key = (uint32_t)c << 8 | block[5];
    if (key == lastKey) return -1;
    lastKey = key;
    // The presets (In Auto) with that character; none: the nearest character that has some
    static const uint8_t NEAR[][3] = {
        {CHAR_CALM, CHAR_FLOWING, CHAR_BEAT}, {CHAR_FLOWING, CHAR_CALM, CHAR_BEAT},
        {CHAR_BEAT, CHAR_FLOWING, CHAR_BUILD}, {CHAR_BUILD, CHAR_BEAT, CHAR_FLOWING},
    };
    int cand[MAX_PRESETS], n = 0;
    for (const auto& row : NEAR) {
        if (row[0] != c) continue;
        for (uint8_t want : row) {
            for (int i = 0; i < presetCount; i++)
                if (presetInAuto(i) && (effectsCharacter(presets[i].effect) & want)) cand[n++] = i;
            if (n) break;
        }
    }
    pickedFrom = n;
    if (!n) return -1;
    // The seed picks, so every play of a track looks the same and every box agrees; a new
    // phrase gets another preset when there is one
    const uint32_t h = (uint32_t)block[5] * 2654435761u ^ (uint32_t)c * 40503u;
    int k = (int)(h % (uint32_t)n);
    if (cand[k] == current && n > 1) k = (k + 1) % n;
    return cand[k] != current ? cand[k] : -1;
}

String musicStatusText() {
    if (!musicSettings.enabled) return "Disabled";
    String s = "sACN universe " + String(musicSettings.universe) + ", address " + String(musicSettings.address);
    if (problem.length()) s += " · " + problem;
    if (!have) return s + " · nothing received";
    if (!musicFresh()) return s + " · nothing for " + String((millis() - rxMs) / 1000) + " s";
    s += " · from " + IPAddress(source).toString();
    s += active ? " · following, " + String(60.0 + block[0] / 2.0, 1) + " BPM" : " · clock not valid (own beat)";
    if (block[10] & 0x80) s += " · intensity " + String((int)roundf(intensity * 100)) + "%";
    if (wantChar) s += " · look: " + String(charName(wantChar)) + " (" + String(pickedFrom) + " presets)";
    else s += " · no audio analysis";
    return s;
}
