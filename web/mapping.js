// ==== Signal map: one signal onto a slider, as MadMapper maps a source to a parameter.
// SHARED: the same, byte for byte, in every box (like common.js). The firmware side is
// src/signal_map.h/.cpp. rangeRow is a strip with two marks and the numbers at its ends;
// musicMapping is a music Animation's editor (Source range, Target range, Toggle, Filter, Curve).
// A music Animation's mapping, as MadMapper maps a signal:
//   Source range: the signal 0..1 (its value now as a white line), two marks: the part that counts
//                 (low in Phase, high in Seconds; above 1 = 1)
//   Target range: the slider's own range, two marks: where the slider goes (From .. To; they may
//                 cross: the slider then moves the other way)
//   Toggle, Filter, Curve: in the shape byte (the firmware packs them; see music_block.h)
const signalLines = [], targetLines = [];  // the live lines: the signal, and where it puts the slider
const traceHist = [];  // per Animation: the last 5 s (100 samples) of [signal, place in the target strip]
function traceDraw(c, vals) {  // a filled curve of 0..1 values, newest on the right
  if (!c || !c.isConnected) return;
  const w = c.clientWidth, hh = c.clientHeight;
  if (c.width != w) c.width = w;
  if (c.height != hh) c.height = hh;
  const g = c.getContext('2d');
  g.clearRect(0, 0, w, hh);
  if (vals.length < 2) return;
  const N = 100, dx = w / (N - 1), x0 = w - (vals.length - 1) * dx;
  g.beginPath();
  g.moveTo(x0, hh);
  vals.forEach((v, i) => g.lineTo(x0 + i * dx, hh - Math.min(1, Math.max(0, v)) * (hh - 2) - 1));
  g.lineTo(w, hh);
  g.closePath();
  g.fillStyle = 'rgba(255,255,255,.18)';
  g.fill();
  g.strokeStyle = 'rgba(255,255,255,.6)';
  g.stroke();
}
function rangeRow(label, lo, hi, a, b, fmt, onChange, help, live) {
  const strip = h('div', {className: 'sig'});
  const band = h('div', {className: 'band'}), now = h('div', {className: 'now'});
  const mk = [h('span', {className: 'mk', textContent: '\u25b2'}), h('span', {className: 'mk', textContent: '\u25b2'})];
  const v = [a, b];
  const ends = [h('input', {type: 'number', step: 'any', style: 'width:5.5em;flex:0 0 auto'}),
                h('input', {type: 'number', step: 'any', style: 'width:5.5em;flex:0 0 auto'})];
  const frac = x => (x - lo) / (hi - lo);
  const place = () => {
    const f0 = Math.min(1, Math.max(0, frac(v[0]))), f1 = Math.min(1, Math.max(0, frac(v[1])));
    band.style.left = Math.min(f0, f1) * 100 + '%'; band.style.width = Math.abs(f1 - f0) * 100 + '%';
    mk[0].style.left = f0 * 100 + '%'; mk[1].style.left = f1 * 100 + '%';
    ends[0].value = fmt(v[0]); ends[1].value = fmt(v[1]);
  };
  mk.forEach((x, k) => {
    x.onpointerdown = ev => {
      x.setPointerCapture(ev.pointerId);
      x.onpointermove = e2 => {
        const r = strip.getBoundingClientRect();
        const f = Math.min(1, Math.max(0, (e2.clientX - r.left) / r.width));
        v[k] = +fmt(lo + f * (hi - lo));
        place();
      };
      x.onpointerup = () => { x.onpointermove = x.onpointerup = null; onChange(v[0], v[1]); };
      ev.preventDefault();
    };
  });
  ends.forEach((e, k) => e.onchange = () => {
    const x = +e.value;
    if (isFinite(x)) { v[k] = Math.min(hi, Math.max(lo, x)); place(); onChange(v[0], v[1]); }
  });
  strip.ondblclick = () => { v[0] = lo; v[1] = hi; place(); onChange(v[0], v[1]); };
  const graph = h('canvas');  // the last seconds of what the line showed, behind it
  strip.append(band, graph, now, ...mk);
  if (live) live(now, graph);
  place();
  return tip(h('div', {className: 'row'}, h('label', {textContent: label}), ends[0], strip, ends[1]), help);
}
function musicMapping(box, mo, m, d, send) {
  const hiOf = () => (mo.seconds != null && mo.seconds <= 1 ? mo.seconds : 1);
  box.append(rangeRow('Source range', 0, 1, mo.phase || 0, hiOf(), x => (+x).toFixed(2),
    (a, b) => { mo.phase = a; mo.seconds = b; send({phase: a, seconds: b}); }, H.sourceRange, (now, graph) => signalLines[m] = {now, graph}));
  const k = d.k || 1, f = x => (+x).toFixed(decimals(d.step));
  box.append(rangeRow('Target range', d.min, d.max, mo.from * k, mo.to * k, f,
    (a, b) => { mo.from = a / k; mo.to = b / k; send({from: mo.from, to: mo.to}); }, H.targetRange,
    (now, graph) => targetLines[m] = {now, graph, lo: d.min, hi: d.max, k}));
  const tog = h('input', {type: 'checkbox', checked: !!mo.toggle});
  tog.onchange = () => { mo.toggle = tog.checked; send({toggle: tog.checked}); };
  box.append(field('Toggle', tog, H.mapToggle));
  box.append(select('Filter', ['Off', 'Smooth', 'Slow', 'Peak hold'], mo.filter || 0, v => { mo.filter = v; send({filter: v}); }, H.mapFilter));
  box.append(slider('Curve', -4, 3.75, 0.25, (mo.curve || 0) / 4, v => (v > 0 ? '+' : '') + v.toFixed(2),
    v => { mo.curve = Math.round(v * 4); throttle('mc' + m, () => send({curve: mo.curve})); }, H.mapCurve));
}
