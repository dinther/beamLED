// beamLED's own page script (after web/common.js)
let N;

// What web/common.js needs to know about beamLED, and where beamLED adds its own to the shared parts
const BOX = {
  name: 'beamLED',
  // the brightness slider, for Music in's map on it
  levelSlider: {key: 'brightness', min: 0, max: 255, step: 1, value: () => S.brightness, row: () => document.getElementById('brightnessRow')},
  keepOn: 'Keep LEDs on',  // the Music in switch that ignores the director's roles
  factoryPalettes: ['Evening', 'Sunset', 'Forest', 'Fire', 'Warm white', 'Red', 'Rainbow', 'Aurora', 'Deep Sea', 'Embers', 'Dusk', 'Candle', 'Beacon', 'Cloud', 'Black', 'sparkle pop', 'Rocket', 'Pogo', 'Electric', 'Neon', 'Acid', 'Strobe red', 'Gold rush', 'Laser show'],  // src/factory_settings.h's and the club colours
  effectLabel: 'Effect',
  wsPath: '/',
  switchFade: true,  // presets change with a fade (Auto's Switch fade)
  // What the music does to a slider (its role letter): [what moves it, what it does]
  loadExtra: async () => { N = await getJson('/api/net'); },
  afterFold: () => previewSync(),
  // OSC bundles from the board (slider moves) and the preview's frames ("BLP5")
  onBinary: data => {
    const u8 = new Uint8Array(data);
    if (u8[0] == 66 && u8[1] == 76 && u8[2] == 80 && u8[3] == 53) { const f = unpack565(data); return f && drawPreview(f); }
    for (const [addr, v] of oscMessages(data)) oscValue(addr, v);
  },
  onAccepted: ws => { ws.send(JSON.stringify({COMMAND: 'LISTEN', DATA: '/'})); pvOn = false; previewSync(); },
  paletteNote: () => {
    const locked = S.paletteLock >= 0 && S.palettes[S.paletteLock];
    return locked ? ' Now the Palette lock (top) plays ' + locked.name + ' instead; this choice is kept and plays again when the lock is off.' : '';
  },
  presetRows: p => {
    const mirX = h('input', {type: 'checkbox', checked: !!p.mirrorX});
    mirX.onchange = () => { p.mirrorX = mirX.checked; markChanged(S.current); post('/api/preset', {index: S.current, mirrorX: mirX.checked}); };
    const mir = h('input', {type: 'checkbox', checked: !!p.mirror});
    mir.onchange = () => { p.mirror = mir.checked; markChanged(S.current); post('/api/preset', {index: S.current, mirror: mir.checked}); };
    return [field('Mirror X', mirX, H.mirrorX), field('Mirror Y', mir, H.mirror)];
  },
  timingModes: ef => ef.steps ? ['Frequency', 'Frequency, follow tempo', 'Beats'] : ['Time', 'Time, follow tempo', 'Beats'],
  afterTiming: (p, ef, inBeats) => ef.steps ? [stepGrid(p, !inBeats)] : [],
  // Sliders go out as OSC over the live connection (an HTTP request without it)
  sendParam: (p, j, v, d) => liveSend('/beamled/slider' + (j + 1), (v - d.min) / (d.max - d.min), () => post('/api/preset', {index: S.current, params: p.params})),
  // Sliders that only count for one setting of a switch slider (Radial): greyed while it is the
  // other way. A switch moved by a motion can be either, so nothing is greyed then.
  paramDeps: (ef, p, rows, moved) => {
    const rad = ef.params.findIndex(d => d.name == 'Radial'), arm = ef.params.findIndex(d => d.name == 'Arms');
    return () => {
      ef.params.forEach((d, j) => {
        if (moved(j)) return;  // greyed for its motion already
        let why = null, rule = false;
        if (rad >= 0 && (/^Centre [XY]$/.test(d.name) || /^Angle/.test(d.name))) {  // Gradient
          rule = true;
          const radial = p.params[rad] >= 0.5;
          if (!moved(rad) && !radial && d.name.startsWith('Centre')) why = 'Radial is off.';
          if (!moved(rad) && radial && d.name.startsWith('Angle')) why = 'Radial is on.';
        }
        if (arm >= 0 && (d.name == 'Weave' || d.name.startsWith('Turn'))) {  // Fibres
          rule = true;
          if (!moved(arm) && p.params[arm] < 0.5) why = 'Arms is 0.';
        }
        if (!rule) return;
        if (why) off(rows[j], why); else on(rows[j]);
      });
    };
  },
  afterSliders: p => [slider('Beat pulse', 0, 1, 0.01, p.pulse, v => v.toFixed(2),
    v => { p.pulse = v; markChanged(S.current); throttle('pulse', () => post('/api/preset', {index: S.current, pulse: v})); }, H.pulse, 'pulse')],
};

// Sliders go to the board as OSC over the live connection: the latest value of each address
// once per screen refresh, applied on the board's next frame. No HTTP request per move. Without
// the live connection: the old way (an HTTP request at most every 120 ms). `persist`: also one
// HTTP request half a second after the last move, so the setting is saved (brightness).
const oscOut = {}, persistTimer = {};
let oscQueued = false;
function oscMessage(addr, v) {
  const pad = n => (n + 4) & ~3, a = pad(addr.length), buf = new ArrayBuffer(a + 4 + 4), u8 = new Uint8Array(buf);
  for (let k = 0; k < addr.length; k++) u8[k] = addr.charCodeAt(k);
  u8[a] = 44; u8[a + 1] = 102;  // ",f"
  new DataView(buf).setFloat32(a + 4, v);
  return buf;
}
function flushOsc() {
  oscQueued = false;
  if (!sock || sock.readyState != 1) return;
  for (const a in oscOut) { sock.send(oscMessage(a, oscOut[a])); delete oscOut[a]; }
}
function liveSend(addr, v, fallback, persist) {
  if (!sock || sock.readyState != 1 || !sock.accepted) return throttle(addr, fallback);
  oscOut[addr] = v;
  if (!oscQueued) { oscQueued = true; requestAnimationFrame(flushOsc); }
  if (persist) { clearTimeout(persistTimer[addr]); persistTimer[addr] = setTimeout(fallback, 500); }
}


const H = {
  on: 'Lights on or off, with a 1 s fade. Same as a long press of the button.',
  brightness: 'Master brightness, after the gamma curve (50% looks half as bright). Saved.',
  backup: 'Output, Link, Music in, layout and network (with the hotspot password). Not the presets.',
  rowOrder: 'Colour order of the row’s LEDs: RGB for most, GRB for many strips.',
  restart: 'Restart: tap twice. Lights out for a few seconds. Hold the button at power-up for config mode (the hotspot as well, for a phone).',
  status: 'Frames per second (target 40) and draw time (budget 25 ms). Temperature: uncalibrated, 60–70 °C is normal. Running: uptime and start reason (brown-out, watchdog or crash mean trouble). Network, WiFi, Link, free memory.',
  auto: 'Presets change by themselves, every so many seconds, beats or bars. Only presets with In Auto take part. Picking a preset restarts the count; waits while the lights are off. Button: double press on, short press off.',
  autoEvery: 'How often Auto changes preset: seconds, or beats or bars on the beat grid.',
  autoOrder: 'In order, or Shuffle (random, never the same twice in a row).',
  inAuto: 'Auto plays this preset. Saved at once.',
  presets: 'Click to play. The button steps through them in this order (short: next, double: Auto on, long: on/off). • = unsaved changes.',
  play: 'Play this preset (with the Switch fade).',
  switchFade: 'Changing preset: fade out, then in, over this many beats in all. 0: cut.',
  add: 'New preset at the end: a copy of the one playing.',
  name: 'Preset name, up to 19 characters.',
  earlier: 'Move one place earlier.',
  later: 'Move one place later.',
  del: 'Delete: click twice within 3 s. The last preset stays.',
  effect: 'Changing it resets the sliders to the new effect’s defaults.',
  palette: 'Colours from the Palettes list. Editing a palette changes every preset using it.',
  timing: 'Time: speeds in their own units. Follow tempo: the speed is set for 120 BPM and scales with the tempo. Beats: one cycle takes a whole number of beats, on the bar (effects with a cycle only).',
  beats: 'Beats per cycle; 4 = one bar. A change eases onto the new grid.',
  reverse: 'Runs the cycle backwards (Beats timing).',
  sparkle: 'Twinkles over every preset, kept across preset changes. 0 = none, 1 = about 8% of the LEDs lit.',
  sparkleBeat: 'When twinkles start: Free (any moment) or on the beat grid, every 4 beats down to 1/8 beat.',
  mirror: 'Mirrors top to bottom.',
  mirrorX: 'Mirrors left to right.',
  sparkleBurst: 'Off: single twinkles. On: a batch flashes on each tick and fades before the next.',
  paletteLock: 'Every preset plays this palette instead of its own. Not saved.',
  preview: 'Live view of the LEDs, up to 15 frames/s, bars at their real spacing, first row on the left. No gamma. Sent only while open and on screen.',
  previewPin: 'Pin (📌): keeps the preview at the top while you scroll. Kept in this browser.',
  previewLook: 'On: bars as diffused strips. Off: bare LEDs with glare. Kept in this browser.',
  steps: 'A set step flashes that third of every bar: Top, Center, Bottom. Beats: 32 steps, a 1/16 note each (8 beats per pattern). Frequency: only the first column, which thirds flash (at least one). Click or drag to set. Lighter boxes are beats.',
  stepsClear: 'Clear all steps (Revert brings them back).',
  effectBrightness: 'Dims the effect, not the Sparkle overlay. On Strobe: only the Background. Saved.',
  sparkleBrightness: 'How strongly the twinkles cover the effect: 0 = not at all, 100% = fully. Saved.',
  sparkleTime: 'Seconds a twinkle lasts (with Through the palette: one run through it). Same amount lit at any time.',
  sparkleThrough: 'Each twinkle runs through the palette, first colour to last (black, black, red: dark, pops red, fades).',
  sparkleStep: '0 = random colours. Above 0: each twinkle this far along the palette from the last. ~0.0005 drifts slowly, 0.01 already looks mixed, 0.5 alternates opposites. Fine on the left, coarse on the right.',
  sparkleColour: 'White, the playing preset’s palette, or any palette. Twinkles replace what is under them: black gives dark twinkles.',
  pulse: 'Brightness accent: full on each beat, dipping between, strongest on the bar. 0 = steady.',
  reset: 'Sliders back to the effect’s defaults (not saved).',
  save: 'Store this preset as it plays now. Unsaved changes play but are lost on a power cut.',
  revert: 'Back to the saved preset.',
  motion: 'Moves one slider between From and To by itself. The slider shows ↔. Up to three per preset.',
  shape: 'Sine: smooth. Linear: steady, sharp turns. Ease in-out: slow at the ends. Hold at ends: rests at each end. Overshoot: a little past each end. Bounce. Random slide: glides to random values. Min max: From, then To, no transition. Random jump: jumps to random values. Sawtooth: From to To, then straight back (Angle −180 to 180: endless turn). Pulse: From at once, settling to To, then again: a beat pulse over 1 beat.',
  periodIn: 'Seconds, or beats (on the beat grid, at From on the bar).',
  periodBeats: 'Beats for one there-and-back (Sawtooth: one run); 4 = one bar.',
  periodSec: 'Seconds for one there-and-back (Sawtooth: one run).',
  from: 'One end, in the slider’s units.',
  to: 'The other end. Below From runs the other way.',
  phase: 'Where in its cycle: 0 = at From, 0.5 = at To. Offsets one motion from another.',
  palettes: 'Shared palettes: each preset picks one. Looping effects wrap from the last colour to the first.',
  palName: 'Palette name, up to 15 characters.',
  palColour: 'Tap to change, drag along to move, drag off (or Delete) to remove.',
  palMid: 'Where the blend is half-way. Double-click (or Home): straight blend. Arrow keys nudge.',
  palVibe: 'The moods this palette fits, in the mood ring’s order (Dreamy runs round to Serene again). Tap a word to turn it on or off (off: dark gray). While the director sends a vibe, a preset with a Character whose palette doesn’t fit it plays one that does (the same on every box), else the nearest. Underlined: the vibe coming in now. Saved.',
  palStops: 'Click the bar to add a colour (up to 7). Drag markers to move them, off the bar to remove (2 stay).',
  palFactory: 'Adds the factory palettes this list lacks (by name) at the end: the board’s own from new, and the club colours Electric, Neon, Acid, Strobe red, Gold rush and Laser show. Nothing is replaced.',
  palAddPalette: 'New palette at the end: a copy of the last one. Up to 32.',
  palDelete: 'Delete: click twice within 3 s. Its presets switch to the first palette.',
  saveAsNew: 'Renamed: Save makes a new preset with this name; this one goes back to its saved state.',
  target: 'Art-Net destination: the pixel controller, a visualiser PC, or a broadcast (x.x.x.255 or 255.255.255.255). Cable only.',
  gamma: 'Brightness curve. 2.2 suits most LEDs; lower = brighter darks, higher = deeper darks.',
  link: 'Enabled: tempo and beat shared with Ableton Live and other Link apps on the network. Disabled: own tempo.',
  music: 'Enabled: the show computer’s music block over sACN (17 channels). While its clock is valid the beat follows it, over Ableton Link and the own tempo; when it stops, the board carries on by itself.',
  musicUniverse: 'sACN universe of the music block (multicast 239.255.x.x, or sent straight to this board).',
  sourceRange: 'The part of the music signal that counts (0..1; the white line: the signal now). Drag the marks in around where it moves: the slider then goes the whole Target range for a signal that only wanders a little (amplified). Double-click: all of it.',
  targetRange: 'Where the slider goes: from the left mark (signal at the low end of its range) to the right one (signal at the top). Cross them to move the slider the other way. Double-click: the whole slider.',
  mapToggle: 'The slider jumps between the two ends of the Target range, at the middle of the Source range: for on/off things.',
  mapFilter: 'Smooth (~0.15 s) and Slow (~0.8 s) take the edge off a jumpy signal; Peak hold jumps up at once and falls back slowly (~0.5 s): good for kicks.',
  mapCurve: '0: straight. Above 0: slow at first, fast near the top (only big signals do much). Below 0: fast at first, then slow (small signals already do a lot).',
  musicKeepOn: 'Enabled: the LEDs stay on whatever the director says (it normally decides who plays when: off, ambient, support, lead, e.g. the laser off in breakdowns), to try a preset with the music. Disabled: the director decides. Saved.',
  musicPick: 'Enabled: the music picks the look. On each new section, build or phrase it cuts, on the bar line, to a preset whose Character suits the section: calm for breakdowns, flowing for bass breaks and vocal grooves, beat for grooves and full sections, build into a drop. Auto waits meanwhile.',
  musicAccents: 'A brightness pulse on every kick, smaller on the snare, slight on the hat (from the audio analysis). 0 = none; between hits the look sits this much lower, so the hits stand out.',
  musicHits: 'Enabled: a drop flashes white on its downbeat, gone over one beat; a one-bar stop blacks the lights out for that bar and slams back on the next.',
  musicTest: 'Fires a drop or a stop now, as the music would, to see it. Needs the music playing (the beat followed) from a track with an audio analysis, and Hits enabled.',
  musicSource: 'What moves the slider: the music\u2019s intensity or build (0..1), a kick, snare or hat (1 on the hit, dying away), or through each beat or bar. From is where it sits at 0, To at 1.',
  levelSource: 'What the music does to the brightness (for the whole box, not per preset). Playing: dark while no track plays, the set brightness while one does. Avg volume: fades with the last 5 seconds of sound, out when the music stops. Or any music source: Volume, Kick … The ▲ marks set where it goes (from dark up to the set brightness unless you drag them), the thin line above how much of the signal counts. Saved with Music in.',
  mapSource: 'What the music does to this slider. Auto: its rule (speed with the intensity, size with the section, direction and position on each event). Off: the music leaves it. Or pick any music source: Volume, Low, Kick, Section, Event \u2026 The \u25b2 marks set where it goes, the thin line above how much of the signal counts (the dot: the signal now). Drag either pair past each other to turn it round. Saved with the preset.',
  mapSteps: 'Event: how the slider jumps on each event. Any value, or that many places across the \u25b2 range, at random or one by one in turn.',
  character: 'What the music may play this preset for, with Pick looks: Calm (breakdowns, vocals without kick), Flowing (bass breaks, grooves with vocals), Beat (grooves, full sections), Build (into a drop), Hit (drops, stops). None: the music never picks it, and the director’s vibe leaves its palette alone. An edit, kept with Save.',
  presetFollow: 'How far the music may move this preset\u2019s sliders (the \u266a ones), times the Music in setting: 0% plays it exactly as set, 100% as the music says, up to 300%. An edit, kept with Save.',
  musicAddress: 'Start address of the music block in that universe (channels address .. address + 16).',
  musicDepth: 'How far the music’s intensity moves Speed, contrast (Dark gaps, Softness) and Background of whatever preset plays. 0 = the preset as it is; 100% = a quarter of the speed in the quietest bars, four times in the fullest; up to 300%. Needs a track with an audio analysis.',
  bpm: 'Tempo. With Link peers it changes everyone’s tempo.',
  latency: 'Frames are drawn this far ahead so beats land on time. Raise it if the lights trail the music.',
  presetsFile: 'Presets, palettes, Auto and Sparkle. Never layout, output or network.',
  loadPresets: 'Replaces the presets and palettes with the file’s. Tap twice.',
  loadSettings: 'Output, Link, Music in, layout and network from the file; presets stay. Restarts. Tap twice.',
  factoryReset: 'Presets and palettes as built in, deleted ones back. Your own are deleted: download them first to keep them.',
  tabShow: 'What plays: preview, brightness, presets, palettes.',
  tabConfig: 'Setting the box up: output, tempo, Music in, OSC, layout, network, settings file, presets file, firmware.',
  firmware: 'Installs a new beamLED firmware from a .bin file. Settings and presets stay. The lights hold their last picture while it uploads (about half a minute), then the board restarts.',
  install: 'Uploads and installs the file, then restarts. Tap twice.',
  osc: 'OSCQuery at beamled.local:80, OSC in on port 8000. The live controls plus slider1…slider8 (the playing preset’s sliders, 0–1).',
  nx: 'LEDs per row.',
  ny: 'Rows.',
  len: 'Row length in metres.',
  rowSpacing: 'Distance between rows in metres.',
  measured: 'Use the uneven row positions built into the firmware (when the row count matches).',
  rowUni: 'Start universe of each row. Over 170 LEDs a row continues into the next universe.',
  fill: 'Number the rows one after another from this universe.',
  restartLeds: 'A new LED count needs a restart: lights out for a few seconds. Click twice.',
  netName: 'Board name: <name>.local, hotspot and update name. After a restart.',
  fallback: 'Automatic: used when no DHCP answers within 10 s. Fixed: always. Empty: 169.254.x.x.',
  ipMode: 'Automatic: DHCP, else the IP below after 10 s. Fixed: always the IP below.',
  netMask: 'Empty: from the address (/24 for 192.168.x).',
  gateway: 'Router to other subnets. Empty: none.',
  apPass: 'Config-mode hotspot password, 8+ characters. Empty: open. - removes a saved one.',
  netSave: 'Save and restart (lights out for a few seconds).',
};



// Palette lock: every preset plays one palette (live only, not saved)
function lockRow() {
  const lock = S.paletteLock == null ? -1 : S.paletteLock;
  const items = () => [{name: 'Each preset’s own', bg: 'linear-gradient(90deg,#3a3a3a,#5a5a5a)'}]
    .concat(S.palettes.map(q => ({name: q.name, bg: palGrad(q)})));
  return gradSelect('Palette lock', items, lock + 1, v => {
    S.paletteLock = v - 1; post('/api/set', {paletteLock: v - 1}); draw(); }, H.paletteLock);
}
// The Sparkle overlay: one for all presets
function sparkleRows(p, ef) {
  const sk = S.sparkle || {amount: 0, beat: 0, burst: false, colour: 0, step: 0, through: false, time: 1.2};
  S.sparkle = sk;
  const send = o => post('/api/sparkle', o);
  const rows = [slider('Sparkle overlay', 0, 1, 0.01, sk.amount, v => v.toFixed(2),
    v => { sk.amount = v; liveSend('/beamled/sparkle', v, () => send({amount: v}), true); },
    H.sparkle + (ef.sparkle ? '' : ' (The playing effect is Sparkle itself: no overlay on it.)'), 'sparkle')];
  rows.push(slider('Sparkle brightness', 0, 255, 1, S.sparkleBrightness == null ? 255 : S.sparkleBrightness, v => Math.round(v / 2.55) + '%',
    v => { S.sparkleBrightness = v; liveSend('/beamled/sparkle_brightness', v / 255, () => post('/api/set', {sparkleBrightness: v}), true); }, H.sparkleBrightness, 'sparkleBrightness'));
  const timeRow = slider('Twinkle time (s)', 0.2, 5, 0.1, sk.time || 1.2, v => v.toFixed(1),
    v => { sk.time = v; liveSend('/beamled/sparkle_time', v, () => send({time: v}), true); }, H.sparkleTime, 'sparkleTime');
  if (sk.beat && sk.burst) off(timeRow, 'bursts last until the next tick.');
  rows.push(timeRow);
  // Listed slow to fast; the codes are the board's (1..4 = 1, 1/2, 1/4, 1/8 beat; 5 = 2, 6 = 4 beats)
  const beatCodes = [0, 6, 5, 1, 2, 3, 4];
  rows.push(select('Sparkle timing', ['Free', '4 beats (1 bar)', '2 beats', '1 beat', '1/2 beat', '1/4 beat', '1/8 beat'],
    Math.max(0, beatCodes.indexOf(sk.beat || 0)), i => {
      sk.beat = beatCodes[i]; send({beat: sk.beat}); draw(); }, H.sparkleBeat));
  const burst = h('input', {type: 'checkbox', checked: !!sk.burst});
  burst.onchange = () => { sk.burst = burst.checked; send({burst: burst.checked}); draw(); };
  const bRow = field('Bursts', burst, H.sparkleBurst);
  if (!sk.beat) off(bRow, 'needs a Sparkle timing other than Free.');
  rows.push(bRow);
  const items = () => {
    const own = S.palettes[S.paletteLock >= 0 ? S.paletteLock : p.palette] || S.palettes[0];
    return [{name: 'White', bg: 'linear-gradient(90deg,#8a8a8a,#e0e0e0)'},
            {name: 'Preset’s palette (now ' + own.name + ')', bg: palGrad(own)}]
      .concat(S.palettes.map(q => ({name: q.name, bg: palGrad(q)})));
  };
  rows.push(gradSelect('Sparkle colour', items, sk.colour || 0, v => { sk.colour = v; send({colour: v}); draw(); }, H.sparkleColour));
  // On a cube curve: the left half gives the fine steps that matter (a hundred or more twinkles
  // start every second), the right end still reaches 0.5 and 1. The value itself is the step.
  const stepOf = q => { const v = q * q * q; return v < 0.01 ? Math.round(v / 0.00005) * 0.00005 : +v.toFixed(2); };
  const showStep = v => !v ? 'random' : v < 0.01 ? v.toFixed(5).replace(/0+$/, '') : v.toFixed(2);
  const stepRow = slider('Colour step', 0, 1, 0.005, Math.cbrt(sk.step || 0),
    q => showStep(stepOf(q)),
    q => { const v = stepOf(q); sk.step = v; liveSend('/beamled/sparkle_colour_step', v, () => send({step: v}), true); }, H.sparkleStep, 'sparkleStep');
  const thr = h('input', {type: 'checkbox', checked: !!sk.through});
  thr.onchange = () => { sk.through = thr.checked; send({through: thr.checked}); draw(); };
  const thrRow = field('Through the palette', thr, H.sparkleThrough);
  if (!sk.colour) off(thrRow, 'Sparkle colour is White.');
  rows.push(thrRow);
  if (!sk.colour) off(stepRow, 'Sparkle colour is White.');
  else if (sk.through) off(stepRow, 'Through the palette is on.');
  rows.push(stepRow);
  return rows;
}
// Two tabs: Show (what is played) and Config (setting the box up). Only the chosen tab's sections
// are on the page; Status is on both. The choice and each tab's scroll position are kept.
let tab = 'show';
try { if (localStorage.getItem('beamled.tab') == 'config') tab = 'config'; } catch (e) {}
const tabScroll = {};
function tabBar() {
  const mk = (k, text, help) => {
    const b = button(text, help, {className: tab == k ? 'on' : ''});
    b.setAttribute('aria-pressed', tab == k ? 'true' : 'false');
    b.onclick = () => {
      if (tab == k) return;
      tabScroll[tab] = scrollY;
      tab = k;
      try { localStorage.setItem('beamled.tab', k); } catch (e) {}
      draw();
      scrollTo(0, tabScroll[k] || 0);
    };
    return b;
  };
  return h('div', {className: 'tabs'}, mk('show', 'Show', H.tabShow), mk('config', 'Config', H.tabConfig));
}
// A value pushed by the board: moved in place on the Show tab (where its slider is); on Config
// it is only kept (no redraw for a slider that isn't there)
const moveShown = (k, v) => { if (tab == 'show') moveSlider(k, v); };

// The state has the playing preset whole and the others by name: another one that plays is
// fetched whole, then drawn
let presetFetch = -1;
function fetchPreset(i) {
  if (presetFetch == i) return;
  presetFetch = i;
  getJson('/api/preset?index=' + i).then(np => {
    presetFetch = -1;
    if (S && S.presets[i] && np && np.params) { S.presets[i] = np; if (S.current == i) draw(); }
  }).catch(() => { presetFetch = -1; });
}

function draw() {
  hideTip();
  const p = S.presets[S.current], ef = p && S.effects[p.effect];
  if (!ef) { reload(); return; }  // the lists changed under this page: fetch them again
  if (!p.params) { fetchPreset(S.current); return; }  // drawn once it is here
  sliders = {};
  const app = document.getElementById('app');
  app.replaceChildren();

  const onb = button(S.on ? 'On' : 'Off', H.on, {className: S.on ? 'on' : ''});
  onb.onclick = () => { S.on = !S.on; post('/api/set', {on: S.on}); draw(); };
  app.append(h('div', {className: 'top'}, h('h1', {textContent: 'beamLED'}), onb));
  app.append(h('div', {className: 'conn', id: 'status'}));  // only when the board can't be reached
  if (S.configMode) app.append(h('div', {className: 'conn', textContent: 'Config mode: the hotspot is on as well as Ethernet; the lights run as normal. Restart (at the bottom) to run without WiFi.'}));

  app.append(tabBar());
  if (tab == 'show') {
    app.append(heading('Preview', H.preview));
    const diffuse = h('input', {type: 'checkbox', checked: !pvBare});
    diffuse.onchange = () => {
      pvBare = !diffuse.checked;
      try { localStorage.setItem('beamled.pvlook', pvBare ? 'bare' : 'diffused'); } catch (e) {}
    };
    const look = field('Diffuse', diffuse, H.previewLook);
    const pin = button('📌', H.previewPin, {className: 'pv-pin' + (pvPinned ? ' on' : '')});
    pin.setAttribute('aria-label', pvPinned ? 'Unpin the preview' : 'Pin the preview');
    pin.setAttribute('aria-pressed', pvPinned ? 'true' : 'false');
    pin.onclick = () => {
      pvPinned = !pvPinned;
      try { localStorage.setItem('beamled.pvpin', pvPinned ? '1' : ''); } catch (e) {}
      draw();
    };
    app.append(h('div', {className: 'card pv-card' + (pvPinned ? ' pinned' : '')}, h('canvas', {id: 'pv'}),
      h('div', {className: 'pv-bar'}, look, pin)));

    app.append(h('div', {className: 'card'},
      Object.assign(slider('Brightness', 0, 255, 1, S.brightness, v => Math.round(v / 2.55) + '%',
        v => { S.brightness = v; liveSend('/beamled/brightness', v / 255, () => post('/api/set', {brightness: v}), true); }, H.brightness, 'brightness'), {id: 'brightnessRow'}),
      slider('Effect brightness', 0, 255, 1, S.effectBrightness == null ? 255 : S.effectBrightness, v => Math.round(v / 2.55) + '%',
        v => { S.effectBrightness = v; liveSend('/beamled/effect_brightness', v / 255, () => post('/api/set', {effectBrightness: v}), true); }, H.effectBrightness, 'effectBrightness'),
      lockRow(), ...sparkleRows(p, ef)));
    app.lastChild.dataset.nofold = '';  // the controls under the preview: not part of its section


    app.append(...presetsSection(), ...presetCard());

    app.append(...palettesSection());
  } else {
    app.append(h('h2', {textContent: 'Output'}));
    const tgt = h('input', {type: 'text', value: S.target});
    tgt.onchange = () => post('/api/set', {target: tgt.value.trim()}).then(() => { S.target = tgt.value.trim(); });
    app.append(h('div', {className: 'card'},
      field('Art-Net to', tgt, H.target),
      slider('Gamma', 1, 3, 0.1, S.gamma, v => v.toFixed(1), v => { S.gamma = v; throttle('g', () => post('/api/set', {gamma: v})); }, H.gamma)));

    app.append(h('h2', {textContent: 'Tempo'}));
    app.append(linkCard());
    app.append(heading('Music in', H.music));
    app.append(musicCard());

    app.append(heading('OSC', H.osc));
    app.append(tip(h('div', {className: 'card'}, h('div', {className: 'hint', id: 'osc'})), H.osc));

    app.append(h('h2', {textContent: 'Layout'}));
    app.append(layoutCard());

    app.append(h('h2', {textContent: 'Network'}));
    app.append(networkCard());

    app.append(heading('Settings file', H.backup));
    app.append(settingsFileCard());

    app.append(heading('Presets file', H.presetsFile));
    app.append(presetsFileCard());

    app.append(heading('Firmware', H.firmware));
    app.append(firmwareCard());
  }

  app.append(...statusSection([['frames', 'Frames'], ['temp', 'Temperature'], ['up', 'Running'], ['net', 'Network'],
    ['wifi', 'WiFi'], ['link', 'Ableton Link'], ['heap', 'Free memory']]));
  applyFolds(app);
  showStatus();
  previewSync();
}





// A new LED count waiting for its restart: kept through redraws (the rest of the card is live)
let layoutCount = null;
function layoutCard() {
  const L = S.layout;
  if (layoutCount && layoutCount.nx == L.nx && layoutCount.ny == L.ny) layoutCount = null;
  const num = (v, step) => h('input', {type: 'number', value: v, step, min: 0});
  const nx = num(layoutCount ? layoutCount.nx : L.nx, 1), ny = num(layoutCount ? layoutCount.ny : L.ny, 1), len = num(L.length, 0.01);
  // Row spacing in metres; the board keeps it as row spacing ÷ LED spacing (aspect)
  const sp = num(+(L.aspect * L.length / Math.max(1, L.nx)).toFixed(3), 0.001);
  const aspect = n => +sp.value / (+len.value / Math.max(1, n));
  const meas = h('input', {type: 'checkbox', checked: L.measured});
  const info = h('div', {className: 'hint'});
  const msg = h('div', {className: 'hint'});
  // Start universe per row; a row uses ceil(LEDs per row / 170) universes from there
  const uni = L.rowUni.slice();
  const ORDERS = ['RGB', 'RBG', 'GRB', 'GBR', 'BRG', 'BGR'];
  const ord = (L.rowOrder || []).slice();
  if (layoutCount) {  // rows past the board's own: as typed
    uni.push(...layoutCount.uni.slice(uni.length));
    ord.push(...layoutCount.ord.slice(ord.length));
  }
  const keep = () => { if (layoutCount) { layoutCount.uni = uni.slice(); layoutCount.ord = ord.slice(); } };
  const orderSel = (v, onch) => {
    const s = tip(h('select', {className: 'ord'}), H.rowOrder);
    ORDERS.forEach((o, k) => s.append(h('option', {value: k, textContent: o, selected: (v || 0) == k})));
    s.onchange = () => onch(+s.value);
    return s;
  };
  const upr = () => Math.max(1, Math.ceil(+nx.value / 170));
  // Everything but the LED count goes live when a field is left (not on every keystroke: typing 20
  // passes through 2). Kept in S.layout at once, so a redraw meanwhile shows it.
  const send = () => {
    keep();
    const rows = Math.max(1, Math.min(64, +ny.value || 1));
    const o = {length: +len.value, aspect: aspect(L.nx), measured: meas.checked, rowUni: uni.slice(0, rows), rowOrder: ord.slice(0, rows)};
    Object.assign(S.layout, o, {rowUni: o.rowUni.slice(0, L.ny), rowOrder: o.rowOrder.slice(0, L.ny)});
    msg.textContent = '';
    post('/api/layout', o).then(r => { if (r && r.layout) { S.layout = r.layout; redraw(); } })
      .catch(e => { msg.textContent = e.message; });
  };
  const grid = tip(h('div', {className: 'unis'}), H.rowUni);
  const table = () => {
    const rows = Math.max(1, Math.min(64, +ny.value || 1));
    while (uni.length < rows) uni.push(uni.length ? uni[uni.length - 1] + upr() : 0);
    while (ord.length < rows) ord.push(0);
    grid.replaceChildren();
    for (let b = 0; b < rows; b++) {
      const range = h('span', {className: 'hint'});
      const showRange = () => range.textContent = upr() > 1 ? '–' + (uni[b] + upr() - 1) : '';
      const inp = h('input', {type: 'number', min: 0, max: 32767, step: 1, value: uni[b]});
      inp.oninput = () => { uni[b] = Math.max(0, Math.round(+inp.value)); keep(); showRange(); upd(); };
      inp.onchange = send;
      showRange();
      grid.append(h('label', {}, h('span', {textContent: 'Row ' + (b + 1)}), inp, range, orderSel(ord[b], v => { ord[b] = v; send(); })));
    }
  };
  const fillFrom = num(uni[0] || 0, 1);
  const fill = button('Fill', H.fill);
  fill.onclick = () => { for (let b = 0; b < uni.length; b++) uni[b] = +fillFrom.value + b * upr(); table(); upd(); send(); };
  const allOrd = orderSel(0, v => { for (let b = 0; b < ord.length; b++) ord[b] = v; table(); send(); });
  const upd = () => {
    const pitch = +len.value / Math.max(1, +nx.value), leds = +nx.value * +ny.value;
    const m = meas.checked && +ny.value == L.measuredRows;
    const used = uni.slice(0, +ny.value), dup = new Set();
    used.forEach((u, i) => used.forEach((v, j) => { if (i != j && u < v + upr() && v < u + upr()) dup.add(i + 1); }));
    info.textContent = 'LED spacing ' + (pitch * 1000).toFixed(1) + ' mm, row spacing ' +
      (m ? 'measured' : (+sp.value).toFixed(3) + ' m') + ' · ' + leds + ' LEDs' +
      (leds > L.maxLeds ? ' (max ' + L.maxLeds + ')' : '') + ' · ' + upr() + ' universe' + (upr() > 1 ? 's' : '') +
      ' per row' + (dup.size ? ' · overlapping universes: rows ' + [...dup].join(', ') : '');
  };
  // A new LED count restarts the board (every buffer set up afresh at its size): a button of its
  // own, clicked twice within 4 s
  const restartBox = h('div');
  let rsArmed = 0;
  const restartRow = () => {
    const n = +nx.value, m = +ny.value, leds = n * m;
    const rs = button('Restart with ' + leds + ' LEDs', H.restartLeds);
    const row = h('div', {className: 'row'}, h('label'), rs);
    rs.onclick = () => {
      if (Date.now() - rsArmed > 4000) {
        rsArmed = Date.now();
        rs.textContent = 'Restart now?';
        setTimeout(() => { if (rsArmed && Date.now() - rsArmed >= 4000) { rsArmed = 0; restartRow(); } }, 4100);
        return;
      }
      rsArmed = 0;
      rs.disabled = true; rs.textContent = 'Restarting…';
      post('/api/layout', {nx: n, ny: m, length: +len.value, aspect: aspect(n), measured: meas.checked,
        rowUni: uni.slice(0, m), rowOrder: ord.slice(0, m)})
      .then(r => {
        if (!r || !r.restarting) { layoutCount = null; return useState(r); }
        S.rev = -1;  // the board counts its changes from 0 again: fetch its state once it is back
        msg.textContent = 'Restarting with ' + leds + ' LEDs… the page reconnects by itself.';
      }).catch(e => { msg.textContent = e.message; restartRow(); });
    };
    if (n == L.nx && m == L.ny) off(row, 'change LEDs per row or Rows first.');
    else if (!(n >= 1 && m >= 1) || leds > L.maxLeds) off(row, 'at most ' + L.maxLeds + ' LEDs.');
    else rs.className = 'warn';  // red while there is a new count to restart with
    restartBox.replaceChildren(row);
  };
  const count = () => {
    rsArmed = 0;
    layoutCount = +nx.value != L.nx || +ny.value != L.ny ? {nx: +nx.value, ny: +ny.value} : null;
    table(); keep(); upd(); restartRow();
  };
  nx.oninput = count;
  ny.oninput = count;
  [len, sp, meas].forEach(e => { e.oninput = upd; e.onchange = send; });
  table();
  upd();
  restartRow();
  return h('div', {className: 'card'},
    field('LEDs per row', nx, H.nx), field('Rows', ny, H.ny), restartBox, field('Row length (m)', len, H.len),
    field('Row spacing (m)', sp, H.rowSpacing),
    field('Measured rows', meas, H.measured),
    tip(h('div', {className: 'row'}, h('label', {textContent: 'Row universes'}), h('span', {className: 'hint', textContent: 'consecutive from'}), fillFrom, fill), H.rowUni),
    tip(h('div', {className: 'row'}, h('label', {textContent: 'Colour order'}), h('span', {className: 'hint', textContent: 'all rows'}), allOrd), H.rowOrder),
    grid, info, msg);
}

// Files: the settings (the installation) and the presets (the looks) apart, so loading someone's
// presets can't break the ceiling
const fileName = what => (N.name || 'beamled') + '-' + what + '-' + new Date().toISOString().slice(0, 10) + '.json';
async function download(url, what, msg) {
  try {
    const r = await fetch(url);
    if (!r.ok) throw new Error(await r.text());
    const a = h('a', {href: URL.createObjectURL(new Blob([await r.text()], {type: 'application/json'})), download: fileName(what)});
    document.body.append(a); a.click(); a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 5000);
    msg.textContent = 'Saved.';
  } catch (e) { msg.textContent = 'Could not download: ' + e.message; }
}
// Firmware: a .bin file uploaded whole; the board checks it, installs it and restarts (the page
// then reloads itself, as for any new firmware)
function firmwareCard() {
  const msg = h('div', {className: 'hint'});
  const file = h('input', {type: 'file', accept: '.bin,application/octet-stream'});
  const label = 'Install and restart';
  const go = button(label, H.install);
  off(go, 'no file chosen.');
  let data = null, armed = 0;
  // What a file says about itself: the app description after the image header (ESP-IDF layout)
  const info = buf => {
    const u = new Uint8Array(buf), text = (o, n) => new TextDecoder().decode(u.subarray(o, o + n)).replace(/\0.*$/s, '');
    if (u.length < 65536 || u[0] != 0xE9 || new DataView(buf).getUint32(32, true) != 0xABCD5432) throw new Error('not a firmware file');
    // The board's mark with its build time (split here, so this page's own text isn't taken for it)
    const mark = new TextEncoder().encode('beamLED firmware' + ' image, built ');
    let at = -1;
    for (let i = 0; at < 0 && i <= u.length - mark.length; i++)
      if (u[i] == mark[0] && mark.every((c, j) => u[i + j] == c)) at = i + mark.length;
    if (at < 0) throw new Error('not a beamLED firmware');
    return 'Built ' + text(at, 24) + ', ' + Math.round(u.length / 1024) + ' KB.';
  };
  file.onchange = async () => {
    data = null; go.textContent = label; go.className = ''; off(go, 'no file chosen.');
    const f = file.files && file.files[0];
    if (!f) { msg.textContent = ''; return; }
    try { const b = await f.arrayBuffer(); msg.textContent = info(b) + ' Running now: built ' + S.build + '.'; data = b; on(go); }
    catch (e) { msg.textContent = 'Can’t use this file: ' + e.message; off(go, 'unusable file.'); }
  };
  go.onclick = () => {
    if (!data) return;
    if (Date.now() - armed > 3000) {
      armed = Date.now(); go.textContent = 'Install now?'; go.className = 'warn';
      setTimeout(() => { if (armed && Date.now() - armed >= 3000) { go.textContent = label; go.className = ''; } }, 3100);
      return;
    }
    armed = 0; go.disabled = true; go.className = '';
    const x = new XMLHttpRequest();
    x.open('POST', '/api/firmware');
    x.upload.onprogress = e => { if (e.lengthComputable) go.textContent = e.loaded < e.total ? 'Uploading ' + Math.round(e.loaded / e.total * 100) + '%' : 'Checking…'; };
    x.onload = () => {
      if (x.status == 200) { go.textContent = 'Installed'; msg.textContent = 'Installed. The board restarts; this page reloads by itself.'; return; }
      msg.textContent = 'Not installed: ' + (x.responseText || x.status) + '. The board runs on as before.';
      go.disabled = false; go.textContent = label;
    };
    x.onerror = () => { msg.textContent = 'Not installed: the connection broke off. The board runs on as before.'; go.disabled = false; go.textContent = label; };
    go.textContent = 'Uploading…';
    x.send(data);
  };
  return h('div', {className: 'card'}, field('Firmware file', file), h('div', {className: 'btns'}, go), msg);
}

// A file input and a load button that asks first (tap twice); check(d) gives the summary or throws
function loadRow(label, help, check, go, msg) {
  const file = h('input', {type: 'file', accept: '.json,application/json'});
  const load = button(label, help);
  off(load, 'no file chosen.');
  let data = null, armed = 0;
  file.onchange = async () => {
    data = null; load.textContent = label; load.className = ''; off(load, 'no file chosen.');
    const f = file.files && file.files[0];
    if (!f) { msg.textContent = ''; return; }
    try { const d = JSON.parse(await f.text()); msg.textContent = check(d); data = d; on(load); }
    catch (e) { msg.textContent = 'Can’t use this file: ' + e.message; off(load, 'unusable file.'); }
  };
  load.onclick = async () => {
    if (!data) return;
    if (Date.now() - armed > 3000) {
      armed = Date.now(); load.textContent = 'Load now?'; load.className = 'warn';
      setTimeout(() => { if (armed && Date.now() - armed >= 3000) { load.textContent = label; load.className = ''; } }, 3100);
      return;
    }
    armed = 0;
    load.disabled = true; load.className = '';
    try { await go(data, t => { load.textContent = t; }); }
    catch (e) { msg.textContent = 'Not loaded: ' + e.message; }
    load.disabled = false; load.textContent = label;
  };
  return [field('Load a file', file), h('div', {className: 'btns'}, load)];
}

function settingsFileCard() {
  const msg = h('div', {className: 'hint'});
  const dl = button('Download settings', H.backup);
  dl.onclick = () => download('/api/backup', 'settings', msg);
  const KEYS = ['beamled', 'output', 'link', 'music', 'layout', 'network'];
  const rows = loadRow('Load settings', H.loadSettings, d => {
    if (d.beamled != 1) throw new Error('not a beamLED settings file');
    const o = d.output || {}, n = d.network || {}, y = d.layout || {};
    return (y.ny ? y.ny + ' rows of ' + y.nx + ' LEDs' : 'No layout') + (o.target ? ', Art-Net to ' + o.target : '') +
      (n.fallback != null ? (n.fixed ? ', fixed IP ' : ', fallback IP ') + (n.fallback || 'automatic') : '') +
      '. Presets stay as they are.';
  }, async d => {
    const o = {};
    KEYS.forEach(k => { if (d[k] != null) o[k] = d[k]; });  // (a file from before holds presets too: left out)
    await post('/api/restore', o);
    S.rev = -1;  // the board restarts and counts its changes from 0: fetch its state once it is back
    msg.textContent = 'Loaded. The board restarts; this page reconnects by itself.';
  }, msg);
  return h('div', {className: 'card'}, h('div', {className: 'btns'}, dl), ...rows, msg);
}

function presetsFileCard() {
  const msg = h('div', {className: 'hint'});
  const dl = button('Download presets', H.presetsFile);
  dl.onclick = () => download('/api/presetsfile', 'presets', msg);
  const rows = loadRow('Load presets', H.loadPresets, d => {
    if (!(d.beamledPresets == 1 || d.beamled == 1) || !Array.isArray(d.presets) || !Array.isArray(d.palettes) || !d.presets.length || !d.palettes.length)
      throw new Error('no beamLED presets in it');
    return d.presets.length + ' presets, ' + d.palettes.length + ' palettes. Loading replaces the presets and palettes on this board.';
  }, async (d, show) => {
    const head = {};
    for (const k in d) if (k != 'presets' && k != 'palettes') head[k] = d[k];
    await post('/api/presetsfile', {begin: head});
    try {
      for (let k = 0; k < d.palettes.length; k++) { show('Palette ' + (k + 1) + '…'); await post('/api/presetsfile', {palette: d.palettes[k]}); }
      for (let i = 0; i < d.presets.length; i++) { show('Preset ' + (i + 1) + ' of ' + d.presets.length + '…'); await post('/api/presetsfile', {preset: d.presets[i]}); }
    } catch (e) { post('/api/presetsfile', {abort: true}).catch(() => {}); S.rev = -1; throw e; }
    useState(await post('/api/presetsfile', {end: true}));
  }, msg);
  // Reset factory presets: typed, so it never happens by a stray tap
  const word = h('input', {type: 'text', placeholder: 'type reset', autocomplete: 'off', spellcheck: false});
  const rs = button('Reset', H.factoryReset);
  const typed = () => word.value.trim().toLowerCase() == 'reset';
  // What a reset deletes: the presets and palettes that aren't factory ones
  const ownPre = S.presets.filter(q => q.factory == null).length, ownPal = S.palettes.filter(q => q.factory == null).length;
  const plural = (n, w) => n + ' ' + w + (n == 1 ? '' : 's');
  const loses = ownPre || ownPal ? 'Deletes your own ' + [ownPre && plural(ownPre, 'preset'), ownPal && plural(ownPal, 'palette')].filter(Boolean).join(' and ') + '.' : '';
  const check = () => { if (typed()) { on(rs); rs.className = 'warn'; } else { off(rs, 'type reset first.'); rs.className = ''; } };
  word.oninput = check;
  check();
  rs.onclick = async () => {
    if (!typed()) return;
    rs.disabled = true; rs.textContent = 'Resetting…';
    try { useState(await post('/api/presetsfile', {reset: 'reset'})); }
    catch (e) { msg.textContent = 'Not reset: ' + e.message; rs.disabled = false; rs.textContent = 'Reset'; }
  };
  return h('div', {className: 'card'}, h('div', {className: 'btns'}, dl), ...rows,
    tip(h('div', {className: 'row'}, h('label', {textContent: 'Factory presets'}), word, rs), H.factoryReset),
    ...(loses ? [h('div', {className: 'hint lose', textContent: loses + ' Download them first to keep them.'})] : []), msg);
}

function networkCard() {
  const name = h('input', {type: 'text', value: N.name, maxLength: 31});
  let fixed = !!N.fixed;
  const autoB = button('Automatic', H.ipMode), fixB = button('Fixed', H.ipMode);
  const showMode = () => { autoB.className = fixed ? '' : 'on'; fixB.className = fixed ? 'on' : ''; };
  autoB.onclick = () => { fixed = false; showMode(); };
  fixB.onclick = () => { fixed = true; showMode(); };
  showMode();
  const fb = h('input', {type: 'text', value: N.fallback, placeholder: 'automatic: ' + N.autoFallback});
  const mask = h('input', {type: 'text', value: N.mask || '', placeholder: 'automatic: ' + N.autoMask});
  const gw = h('input', {type: 'text', value: N.gateway || '', placeholder: 'none'});
  const ap = h('input', {type: 'password', placeholder: N.apPassSet ? 'saved (leave empty to keep, - to remove)' : 'open hotspot'});
  const msg = h('div', {className: 'hint'});
  const save = button('Save and restart', H.netSave);
  save.onclick = () => post('/api/net', {name: name.value, fallback: fb.value, fixed, mask: mask.value, gateway: gw.value, apPass: ap.value})
    .then(() => { msg.textContent = 'Restarting... reconnect at http://' + (fixed ? (fb.value.trim() || N.autoFallback) : name.value + '.local') + ' in a few seconds.'; })
    .catch(e => { msg.textContent = e.message; });
  return h('div', {className: 'card'},
    tip(h('div', {className: 'row'}, h('label', {textContent: 'Address'}), h('div', {className: 'btns'}, autoB, fixB)), H.ipMode),
    field('IP address', fb, H.fallback), field('Subnet mask', mask, H.netMask), field('Gateway', gw, H.gateway),
    field('Name', name, H.netName), field('Hotspot password', ap, H.apPass),
    h('div', {className: 'btns', style: 'justify-content:flex-end'}, save), msg,
    h('p', {className: 'hint', textContent: 'Ethernet only. Automatic: DHCP first; with no answer after 10 s the IP address above is used. Fixed: that address at once. No WiFi in normal running. Hold the button on the board while it powers up for config mode: a hotspot named after the board with this page at http://192.168.4.1, next to Ethernet and the lights as normal, until the next restart.'}));
}

// Settings file: download everything as one file, or load one (it replaces everything, then the
// board restarts). The file holds the hotspot password: keep it like a password.

// Ableton's guidelines: name it "Ableton Link" in full, its state as Enabled / Disabled
function linkCard() {
  const L = S.link;
  const btn = button(L.enabled ? 'Enabled' : 'Disabled', H.link, {className: L.enabled ? 'on' : ''});
  btn.onclick = () => { L.enabled = !L.enabled; post('/api/link', {enabled: L.enabled}).then(st => { Object.assign(S, st); draw(); }); };
  const bpm = h('input', {type: 'number', min: 20, max: 999, step: 0.1, value: L.bpm, id: 'bpm'});
  bpm.onchange = () => post('/api/link', {bpm: +bpm.value});
  return h('div', {className: 'card'},
    tip(h('div', {className: 'row'}, h('label', {textContent: 'Ableton Link'}), btn, h('span', {className: 'hint', id: 'peers'})), H.link),
    tip(h('div', {className: 'row'}, h('label', {textContent: 'BPM'}), bpm,
      h('span', {className: 'hint', textContent: 'with Ableton Link enabled, this sets everyone’s tempo'})), H.bpm),
    slider('Latency (ms)', 0, 200, 1, S.linkLatency, v => v.toFixed(0),
      v => { S.linkLatency = v; throttle('lat', () => post('/api/link', {latency: v})); }, H.latency),
    h('p', {className: 'hint', textContent: 'Ableton and Ableton Link are trademarks of Ableton AG.'}));
}

// Music in: the director's block over sACN

function showStatus() {
  const L = S.link || {};
  const st = stat;
  st('frames', S.fps + ' fps · render ' + S.renderMs + ' ms');
  st('temp', S.tempC != null ? Math.round(S.tempC) + ' °C (chip)' : '');
  st('net', S.net || '');
  st('wifi', S.wifi || '');
  st('link', !L.enabled ? 'Disabled' : (L.peers > 0 ? L.peers + ' peer' + (L.peers == 1 ? '' : 's') : 'no peers') + ' · ' + (L.bpm || 120) + ' BPM');
  showShared();  // running, memory, Auto's count, the music's line
  const pe = document.getElementById('peers');
  if (pe) pe.textContent = L.enabled ? (L.peers > 0 ? L.peers + ' peer' + (L.peers == 1 ? '' : 's') : 'no peers') : '';
  const b = document.getElementById('bpm');
  if (b && document.activeElement != b) b.value = L.bpm;
  const o = document.getElementById('osc');
  if (o) o.textContent = S.osc || '';
}

// ---- live: no polling. The board pushes over a WebSocket on its HTTP server (OSCQuery's too): every
// change of a value as OSC (whoever made it: MIMa, the button, another browser), and as text
// its status once a second, a change counter for what OSC doesn't carry (names, the preset
// list, layout: the page reloads).
// A parameter's OSC name, as the board makes it: lower case up to any "(unit)", spaces as _
const slug = n => n.split('(')[0].toLowerCase().replace(/[^a-z0-9 ]/g, '').trim().replace(/ +/g, '_');

function oscMessages(buf, out = []) {
  const u8 = new Uint8Array(buf), dv = new DataView(buf);
  let p = 0;
  const str = () => { let e = p; while (e < u8.length && u8[e]) e++; const s = String.fromCharCode(...u8.subarray(p, e)); p = (e + 4) & ~3; return s; };
  const addr = str();
  if (addr == '#bundle') {
    p = 16;
    while (p + 4 <= u8.length) { const n = dv.getUint32(p); out.push(...oscMessages(buf.slice(p + 4, p + 4 + n))); p += 4 + n; }
    return out;
  }
  const tags = str(), args = [];
  for (const t of tags.slice(1)) {
    if (t == 'f') { args.push(dv.getFloat32(p)); p += 4; }
    else if (t == 'i') { args.push(dv.getInt32(p)); p += 4; }
    else if (t == 'r') { args.push('#' + (dv.getUint32(p) >>> 8).toString(16).padStart(6, '0')); p += 4; }
    else if (t == 'T' || t == 'F') args.push(t == 'T');
  }
  out.push([addr, args[0]]);
  return out;
}

// The step pattern of a preset whose effect has steps (Strobe): 4 lanes x 32 steps, each lane a
// number with bit s for step s. Click to toggle a box; dragging paints the same way across boxes.
const LANES = ['Top', 'Center', 'Bottom'];
let seqPaint = null;  // while dragging over a step grid: true = setting boxes, false = clearing
addEventListener('pointerup', () => { seqPaint = null; });
addEventListener('pointercancel', () => { seqPaint = null; });
// firstOnly (Frequency timing): only the first column counts, the rest is greyed
function stepGrid(p, firstOnly) {
  if (!Array.isArray(p.steps)) p.steps = [0, 0, 0, 0];
  const send = () => throttle('steps', () => post('/api/preset', {index: S.current, steps: p.steps}));
  const grid = h('div', {className: 'seq'});
  // Frequency: at least one third in the first column (an empty one would never flash)
  const firstSet = () => [0, 1, 2].filter(k => p.steps[k] & 1).length;
  const set = (k, b, box, v) => {
    if (firstOnly && b == 0 && !v && firstSet() <= 1) return;  // the last one stays
    const bit = (1 << b) >>> 0;
    p.steps[k] = (v ? (p.steps[k] | bit) : (p.steps[k] & ~bit)) >>> 0;
    box.classList.toggle('on', v);
    send();
  };
  // Every step the same width; the gaps between beats and between the bars are columns of their own
  const cols = ['3.6em'];
  for (let b = 0; b < 32; b++) { if (b && b % 4 == 0) cols.push(b == 16 ? '6px' : '2px'); cols.push('1fr'); }
  grid.style.gridTemplateColumns = cols.join(' ');
  const at = (el, row, b) => { el.style.gridRow = row; el.style.gridColumn = b < 0 ? 1 : 2 + b + (b >> 2); return el; };
  for (let b = 0; b < 32; b += 4)
    grid.append(at(h('span', {className: 'bt', textContent: (b / 4) % 4 + 1}), 1, b));
  LANES.forEach((name, k) => {
    grid.append(at(h('span', {className: 'ln', textContent: name}), k + 2, -1));
    for (let b = 0; b < 32; b++) {
      const box = at(h('span', {className: 'st' + (b % 4 == 0 ? ' q' : '') + ((p.steps[k] >>> b) & 1 ? ' on' : '') + (firstOnly && b ? ' na' : '')}), k + 2, b);
      if (firstOnly && b) box.dataset.tip = 'Unavailable: Timing is Frequency: only the first column (which thirds flash) counts.';
      box.onpointerdown = e => {
        e.preventDefault();
        seqPaint = !box.classList.contains('on');
        set(k, b, box, seqPaint);
        try { box.releasePointerCapture(e.pointerId); } catch (x) {}  // touch: let the drag reach other boxes
      };
      box.onpointerenter = () => { if (seqPaint != null && box.classList.contains('on') != seqPaint) set(k, b, box, seqPaint); };
      grid.append(box);
    }
  });
  const clear = button('Clear pattern', H.stepsClear);
  clear.onclick = () => { p.steps = [0, 0, 0, 0]; post('/api/preset', {index: S.current, steps: p.steps}); draw(); };
  return h('div', {}, tip(grid, H.steps), h('div', {className: 'row'}, h('label'), clear));
}
function oscValue(addr, v) {
  const a = addr.split('/');
  if (a[1] != 'beamled' || !S) return;
  if (a.length == 3) {
    if (a[2] == 'brightness') { S.brightness = Math.round(v * 255); moveShown('brightness', S.brightness); }
    else if (a[2] == 'effect_brightness') { S.effectBrightness = Math.round(v * 255); moveShown('effectBrightness', S.effectBrightness); }
    else if (a[2] == 'sparkle_brightness') { S.sparkleBrightness = Math.round(v * 255); moveShown('sparkleBrightness', S.sparkleBrightness); }
    else if (a[2] == 'on') { if (S.on != v) { S.on = v; redraw(); } }
    else if (a[2] == 'preset') {
      // a preset this page doesn't have yet (one was just added): fetch the list first
      if (v - 1 >= S.presets.length) reload();
      else if (S.current != v - 1) { S.current = v - 1; redraw(); }
    }
    else if (a[2] == 'link') { if (S.link.enabled != v) { S.link.enabled = v; redraw(); } }
    else if (a[2] == 'auto') { if (S.auto && S.auto.enabled != v) { S.auto.enabled = v; redraw(); } }
    else if (S.sparkle && a[2] == 'sparkle') { S.sparkle.amount = v; moveShown('sparkle', v); }
    else if (S.sparkle && a[2] == 'sparkle_timing') { if (S.sparkle.beat != v) { S.sparkle.beat = v; redraw(); } }
    else if (S.sparkle && a[2] == 'sparkle_burst') { if (S.sparkle.burst != !!v) { S.sparkle.burst = !!v; redraw(); } }
    else if (S.sparkle && a[2] == 'sparkle_colour') { if (S.sparkle.colour != v) { S.sparkle.colour = v; redraw(); } }
    else if (a[2] == 'palette') { if (S.paletteLock != v - 1) { S.paletteLock = v - 1; redraw(); } }
    else if (S.sparkle && a[2] == 'sparkle_time') { S.sparkle.time = v; moveShown('sparkleTime', v); }
    else if (S.sparkle && a[2] == 'sparkle_through') { if (S.sparkle.through != !!v) { S.sparkle.through = !!v; redraw(); } }
    else if (S.sparkle && a[2] == 'sparkle_colour_step') { S.sparkle.step = v; moveShown('sparkleStep', Math.cbrt(v)); }
    else if (/^slider\d$/.test(a[2])) {  // the playing preset's slider, 0..1 over its range
      const p = S.presets[S.current], j = +a[2].slice(6) - 1, d = p && S.effects[p.effect].params[j];
      if (!d || !p.params) return;
      let x = d.min + v * (d.max - d.min);
      if (d.step >= 1) x = Math.round(x);
      if (Math.abs(x - p.params[j]) < Math.max(d.step, 1e-6) * 0.5) return;  // our own echo
      p.params[j] = x;
      moveShown('p' + j, x);
      paramDeps();
      markChanged(S.current);
    }
    return;
  }
}

// ---- Live preview: frames from the board while the Preview section is open and the tab shows
let pvOn = false, pvOff = null, pvDots = null, pvDotImg = null;
let pvMaxSent = 0;  // the points per row last asked for
let pvBare = false;  // Look: bare LEDs with bloom (else diffused bars); kept in this browser
let pvPinned = false;  // the preview stays at the top of the screen while scrolling; kept in this browser
try { pvPinned = localStorage.getItem('beamled.pvpin') == '1'; } catch (e) {}
try { pvBare = localStorage.getItem('beamled.pvlook') == 'bare'; } catch (e) {}
let pvSeen = true, pvWatch = null;  // the preview on screen (not scrolled away)
function previewSync() {
  const cv = document.getElementById('pv');
  if (cv && (!pvWatch || pvWatch.cv != cv) && 'IntersectionObserver' in window) {
    if (pvWatch) pvWatch.disconnect();
    pvWatch = new IntersectionObserver(es => { pvSeen = es[es.length - 1].isIntersecting; previewSync(); });
    pvWatch.cv = cv;
    pvWatch.observe(cv);
  }
  const want = !!cv && !cv.closest('[hidden]') && document.visibilityState == 'visible' && pvSeen;
  // Points per row: a preview this size can't show more (neighbouring LEDs merge on the board)
  const max = 200;
  if ((want == pvOn && (!want || max == pvMaxSent)) || !sock || sock.readyState != 1 || !sock.accepted) return;
  sock.send(JSON.stringify({COMMAND: 'PREVIEW', DATA: want, MAX: max}));
  pvOn = want;
  pvMaxSent = max;
}
// "BLP5": points per row, rows, then each point in 16-bit colour (RGB565): to the 8-bit RGB
// frame the drawing takes, one entry per LED. With more LEDs than points (long rows: the board
// merges neighbours), each point lights all the LEDs it stands for, so no LED is left out.
function unpack565(buf) {
  const s = new Uint8Array(buf), ns = s[4] | s[5] << 8, ny = s[6] | s[7] << 8, n = ns * ny;
  if (s.length < 8 + n * 2 || !ns) return null;
  const v = new Uint16Array(buf.slice(8, 8 + n * 2));
  const L = S && S.layout, nx = L && L.ny == ny && L.nx >= ns ? L.nx : ns, g = Math.ceil(nx / ns);
  const o = new Uint8Array(8 + nx * ny * 3);
  o.set([66, 76, 80, 86, nx & 255, nx >> 8, ny & 255, ny >> 8]);
  for (let b = 0, t = 8; b < ny; b++)
    for (let i = 0; i < nx; i++, t += 3) {
      const p = v[b * ns + Math.min(ns - 1, (i / g) | 0)], r = p >> 11, gr = p >> 5 & 63, bl = p & 31;
      o[t] = r << 3 | r >> 2; o[t + 1] = gr << 2 | gr >> 4; o[t + 2] = bl << 3 | bl >> 2;
    }
  return o.buffer;
}
document.addEventListener('visibilitychange', previewSync);
// The layout from below, the first row on the left: each row at its place, its LEDs up the
// bar. The frame goes into a small image (a column per row) and each column is stretched to scale.
function drawPreview(buf) {
  const cv = document.getElementById('pv');
  if (!cv || !S) return;
  const u8 = new Uint8Array(buf), nx = u8[4] | u8[5] << 8, ny = u8[6] | u8[7] << 8;
  if (u8.length < 8 + nx * ny * 3 || !nx || !ny) return;
  const L = S.layout || {};
  const ry = L.rowY && L.rowY.length == ny ? L.rowY : Array.from({length: ny}, (_, b) => b * 0.5);
  const len = L.length || 5, y0 = ry[0], depth = Math.max(ry[ny - 1] - y0, len * 0.05);
  // Sized in the screen's own pixels so that a bar is a whole number of pixels per LED: every LED
  // on its own pixel, evenly spaced (no 2-then-3 pattern), the layout in its true proportions
  const dpr = window.devicePixelRatio || 1, box = cv.parentElement, cs = getComputedStyle(box);
  const avail = (box.clientWidth - parseFloat(cs.paddingLeft) - parseFloat(cs.paddingRight)) * dpr;
  const M = Math.round(12 * dpr);  // a small margin round the bars, in screen pixels (room for the glow)
  const maxH = innerHeight * 0.8 * dpr;  // a layout of few rows can't make it taller than the window
  const per = Math.max(1, Math.min(Math.floor((avail - 2 * M) / depth * len / nx), Math.floor((maxH - 2 * M) / nx)));  // pixels per LED
  const scale = per * nx / len;  // screen pixels per metre
  const W = Math.round(depth * scale) + 2 * M, H = per * nx + 2 * M;
  if (cv.width != W || cv.height != H) {
    cv.width = W; cv.height = H; cv.style.width = W / dpr + 'px'; cv.style.height = H / dpr + 'px';
  }
  if (pvBare) return drawBare(u8, nx, ny, cv, ry, y0, M, scale, W, H, dpr, per);
  if (!pvOff || pvOff.width != ny || pvOff.height != nx) { pvOff = document.createElement('canvas'); pvOff.width = ny; pvOff.height = nx; }
  const oc = pvOff.getContext('2d'), img = oc.createImageData(ny, nx), d = img.data;
  for (let b = 0; b < ny; b++)
    for (let i = 0; i < nx; i++) {
      const s = 8 + (b * nx + i) * 3, t = (i * ny + b) * 4;
      d[t] = u8[s]; d[t + 1] = u8[s + 1]; d[t + 2] = u8[s + 2]; d[t + 3] = 255;
    }
  oc.putImageData(img, 0, 0);
  const c = cv.getContext('2d');
  c.setTransform(1, 0, 0, 1, 0, 0);
  c.imageSmoothingEnabled = true;
  c.fillStyle = '#000'; c.fillRect(0, 0, W, H);
  const top = M, tall = per * nx;
  const glow = 'filter' in c;
  for (const pass of glow ? [0, 1] : [1]) {
    c.filter = pass == 0 ? 'blur(' + 6 * dpr + 'px)' : 'none';
    c.globalAlpha = pass == 0 ? 0.9 : 1;
    const w = (pass == 0 ? 14 : 5) * dpr;
    for (let b = 0; b < ny; b++) c.drawImage(pvOff, b, 0, 1, nx, M + (ry[b] - y0) * scale - w / 2, top, w, tall);
  }
  c.filter = 'none'; c.globalAlpha = 1;
}
// Bare LEDs: every LED one point of light at its place (written straight into an image, no call
// per LED). The glare comes from a coarse image (a cell per 4 x 4 pixels) where neighbouring LEDs
// add up, as their glare does in a camera: blurred and laid on top it is the bloom, and bright
// LEDs go towards white in the middle with their colour in the glare.
let pvGlow = null, pvGlowImg = null, pvAcc = null;
function drawBare(u8, nx, ny, cv, ry, y0, M, scale, W, H, dpr, per) {
  const w = Math.max(1, Math.round(W)), h = Math.max(1, Math.round(H));
  const G = 4, gw = Math.ceil(w / G), gh = Math.ceil(h / G);
  if (!pvDots || pvDots.width != w || pvDots.height != h) {
    pvDots = document.createElement('canvas'); pvDots.width = w; pvDots.height = h;
    pvDotImg = pvDots.getContext('2d').createImageData(w, h);
    pvGlow = document.createElement('canvas'); pvGlow.width = gw; pvGlow.height = gh;
    pvGlowImg = pvGlow.getContext('2d').createImageData(gw, gh);
    pvAcc = new Float32Array(gw * gh * 3);
  }
  const d = pvDotImg.data, acc = pvAcc;
  d.fill(0); acc.fill(0);
  // Each LED a square dot that grows with the spacing: about a third of it, at least 2 pixels wide
  const dot = Math.max(2, Math.round(per * 0.35)), dh = Math.max(1, Math.min(dot, per - 1));
  const round = dot >= 3 && dh >= 3;  // big enough to round: leave out the corner pixels
  const top = M, mid = (per - dh + 1) >> 1;
  for (let b = 0; b < ny; b++) {
    const x = M + Math.round((ry[b] - y0) * scale) - (dot >> 1);  // the dot: x .. x + dot - 1
    if (x < 0 || x + dot > w) continue;
    const gx = (x / G) | 0;
    for (let i = 0; i < nx; i++) {
      const y = top + i * per + mid;  // exactly per pixels apart
      if (y < 0 || y + dh > h) continue;
      const s = 8 + (b * nx + i) * 3, g = (((y / G) | 0) * gw + gx) * 3;
      const r = u8[s], gr = u8[s + 1], bl = u8[s + 2];
      for (let yy = y; yy < y + dh; yy++) {
        const edge = round && (yy == y || yy == y + dh - 1);  // top and bottom rows lose their corners
        for (let t = (yy * w + x) * 4 + (edge ? 4 : 0), e = (yy * w + x + dot - (edge ? 1 : 0)) * 4; t < e; t += 4) {
          d[t] = r; d[t + 1] = gr; d[t + 2] = bl; d[t + 3] = 255;
        }
      }
      acc[g] += r; acc[g + 1] += gr; acc[g + 2] += bl;
    }
  }
  pvDots.getContext('2d').putImageData(pvDotImg, 0, 0);
  const gd = pvGlowImg.data;
  for (let k = 0, n = gw * gh; k < n; k++) {
    gd[4 * k] = acc[3 * k] * 0.55; gd[4 * k + 1] = acc[3 * k + 1] * 0.55; gd[4 * k + 2] = acc[3 * k + 2] * 0.55; gd[4 * k + 3] = 255;
  }
  pvGlow.getContext('2d').putImageData(pvGlowImg, 0, 0);
  const c = cv.getContext('2d');
  c.setTransform(1, 0, 0, 1, 0, 0);
  c.filter = 'none'; c.globalAlpha = 1; c.globalCompositeOperation = 'source-over';
  c.fillStyle = '#000'; c.fillRect(0, 0, W, H);
  c.globalCompositeOperation = 'lighter';
  // the bloom: the coarse glare, smoothly enlarged and softened
  c.imageSmoothingEnabled = true;
  if ('filter' in c) c.filter = 'blur(' + 5 * dpr + 'px)';
  c.drawImage(pvGlow, 0, 0, W, H);
  c.filter = 'none';
  c.globalAlpha = 0.6;
  c.drawImage(pvGlow, 0, 0, W, H);  // a tighter, brighter core of glare
  c.globalAlpha = 1;
  // the points themselves, sharp, added twice so bright ones go white
  c.imageSmoothingEnabled = false;
  c.drawImage(pvDots, 0, 0, W, H);
  c.drawImage(pvDots, 0, 0, W, H);
  c.globalCompositeOperation = 'source-over';
}

load().then(live);
