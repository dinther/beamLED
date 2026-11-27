// ---- web/common.js: shared by beamLED and LaserBoks, byte for byte the same in both repos (like
// the music block core). scripts/build_page.py puts it ahead of each box's own web/box.js. A fix
// here lands in both: make it in one repo and copy the file to the other.

const $ = s => document.querySelector(s);
const esc = s => String(s).replace(/[&<>"]/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
const h = (tag, props, ...kids) => { const e = Object.assign(document.createElement(tag), props || {}); e.append(...kids); return e; };
// As many decimals as a slider's step shows (0.25: 2, 0.005: 3)
const decimals = step => step >= 1 ? 0 : Math.min(3, Math.ceil(-Math.log10(step) - 1e-9));

// ---- tooltips: data-tip on a control or its row. Mouse: hover. Touch: tap the label, or
// long-press a button. The hint shows in a bar at the bottom of the screen, as wide as the page's
// column, so it never covers the control being used.
const tipBox = document.getElementById('tip');
let tipFor = null, touch = false;
const tip = (el, text) => { if (el && text) el.dataset.tip = text; return el; };
// A control that can't be used now stays on the page, greyed, and its hint says why. Inside a
// row the inputs are disabled and let the pointer through to the row (whose hint shows); a lone
// button keeps its hint and has its clicks stopped (on touch, a tap shows the hint instead).
function off(el, why) {
  if (el.dataset.tip0 == null) el.dataset.tip0 = el.dataset.tip || '';
  el.dataset.tip = (el.dataset.tip0 ? el.dataset.tip0 + ' ' : '') + 'Unavailable: ' + why;
  el.classList.add('na');
  el.setAttribute('aria-disabled', 'true');
  el.querySelectorAll('input,select,button').forEach(c => { c.disabled = true; });
  if (el.matches('button')) el.tabIndex = -1;
  return el;
}
function on(el) {
  if (el.dataset.tip0 != null) { el.dataset.tip = el.dataset.tip0; delete el.dataset.tip0; }
  el.classList.remove('na');
  el.removeAttribute('aria-disabled');
  el.querySelectorAll('input,select,button').forEach(c => { c.disabled = false; });
  if (el.matches('button')) el.removeAttribute('tabindex');
  return el;
}
document.addEventListener('click', e => {
  const o = e.target.closest && e.target.closest('.na');
  if (!o) return;
  e.preventDefault(); e.stopImmediatePropagation();
  if (touch) showTip(o);
}, true);
function showTip(el) {
  tipKeep();
  tipFor = el; tipBox.textContent = el.dataset.tip; tipBox.style.display = 'block';
  const app = document.getElementById('app'), m = app.getBoundingClientRect(), cs = getComputedStyle(app);
  const left = Math.max(0, m.left + parseFloat(cs.paddingLeft)), right = Math.min(innerWidth, m.right - parseFloat(cs.paddingRight));
  tipBox.style.left = left + 'px';
  tipBox.style.width = Math.max(0, right - left) + 'px';
}
// The bar takes the mouse: while the mouse is over it, it stays (to read it, scroll it or select
// its text), whatever happens under it. Leaving a control (or the bar) for a place without a hint,
// it goes after a moment, so the mouse can travel from the control down to the bar.
const overBar = () => !touch && tipBox.style.display != 'none' && tipBox.matches(':hover');
let tipHide = null;
const tipKeep = () => { clearTimeout(tipHide); tipHide = null; };
function hideTip() { tipKeep(); if (overBar()) return; tipFor = null; tipBox.style.display = 'none'; }
const hideTipSoon = () => { if (!tipHide) tipHide = setTimeout(() => { tipHide = null; hideTip(); }, 400); };
addEventListener('pointerdown', e => { touch = e.pointerType != 'mouse'; }, true);
document.addEventListener('mouseover', e => {
  if (touch) return;
  if (tipBox.contains(e.target)) { tipKeep(); return; }
  // An open palette list: no hint over it (the bar would cover its lowest entries)
  if (typeof openMenu != 'undefined' && openMenu && e.target.closest && e.target.closest('.pdd ul')) { hideTip(); return; }
  const t = e.target.closest('[data-tip]');
  if (!t) hideTipSoon(); else { tipKeep(); if (t != tipFor) showTip(t); }
});
tipBox.addEventListener('mouseleave', () => { if (!touch) hideTipSoon(); });
document.addEventListener('click', e => {
  const t = e.target.closest('[data-tip]');
  if (touch && t && e.target.tagName == 'LABEL') showTip(t);  // headings fold; their help: long press
  else if (touch) hideTip();
}, true);
document.addEventListener('contextmenu', e => {
  const t = e.target.closest('[data-tip]');
  if (t && touch) { e.preventDefault(); showTip(t); }
});
// The page scrolling takes the control away from under the mouse (the bar's own scrolling doesn't)
addEventListener('scroll', e => { if (!touch && e.target != tipBox) hideTip(); }, true);

// ==== The page's state and requests (S: the state from /api/state plus S.effects from /api/effects,
// the list of effects or programs; each box's web/box.js defines BOX, H and draw())
let S;
let paramDeps = () => {};  // the playing preset's slider dependencies (greying), set by its card
let saveBtn = null, revertBtn = null;  // the playing preset's Save and Revert: lit by any edit
// Clicking a preset plays it at once; unsaved changes stay with the one left (marked) until Save or Revert
function switchPreset(i) { S.current = i; S.on = true; post('/api/set', {current: i}); draw(); }
function markChanged(i) {
  if (!S || !S.presets[i]) return;
  S.presets[i].changed = true;
  if (saveBtn && i == S.current) { on(saveBtn); saveBtn.className = 'on'; saveBtn.textContent = 'Save •'; }
  if (revertBtn && i == S.current) on(revertBtn);
}
const post = (u, o) => {
  if (u == '/api/preset' && !o.save && !o.revert && o.auto == null) markChanged(o.index);  // In Auto isn't a preset edit
  // A box that counts its changes (rev) says so in its answers: the page knows its own change
  // and doesn't reload for it
  return fetch(u, {method: 'POST', body: JSON.stringify(o)}).then(r => r.ok ? r.json() : r.text().then(t => { throw new Error(t); }))
    .then(j => { if (j && j.rev != null && S && !(S.rev >= j.rev)) S.rev = j.rev; return j; });
};

// At most one request per key every 120 ms while a slider moves; the last value always goes out
const pend = {};
function throttle(k, fn) {
  if (pend[k]) { pend[k] = fn; return; }
  fn(); pend[k] = true;
  setTimeout(() => { const f = pend[k]; delete pend[k]; if (typeof f == 'function') throttle(k, f); }, 120);
}

// ---- A rate slider follows the preset's Timing: Time is seconds, Tempo and Beats are per beat.
// Each box keeps one unit (the one in the slider's name: LaserBoks per beat, beamLED per second);
// the page shows the other where the timing calls for it, counting a beat as 0.5 s (120 BPM), so
// switching the timing keeps the look at 120 BPM. Read from the unit in brackets:
//   beats/x  -> s/x (x0.5)    beats -> s (x0.5)    rounds/bar -> rounds/min (x30)    x/beat -> x/s (x2)   [per beat, shown in Time]
//   x/s -> x/beat (x0.5)      rpm -> deg/beat (x3)    Hz -> per beat (x0.5)    s -> beats (x2)   [per second, in Tempo and Beats]
// Animations' From and To and the music's limits on such a slider show the same unit
function unitView(d, timing) {
  // A wide range above zero (the top 40 times the bottom or more) moves on a log scale: as fine
  // at the bottom as at the top, in proportion
  const v = {name: d.name, min: d.min, max: d.max, step: d.step, def: d.def, help: d.help, role: d.role, k: 1,
    log: d.min > 0 && d.max >= 40 * d.min && d.maxPer == null && d.maxOf == null};
  const m = /^(.*)\(([^)]*)\)\s*$/.exec(d.name);
  if (!m) return v;
  const u = m[2], time = timing == 0;
  let r = null, x;
  if ((x = /^beats\/(.+)$/.exec(u))) r = ['s/' + x[1], 0.5, true];
  else if (u == 'rounds/bar') r = ['rounds/min', 30, true];
  else if (u == 'beats') r = ['s', 0.5, true];
  else if ((x = /^(.+)\/beat$/.exec(u))) r = [x[1] + '/s', 2, true];
  else if (u == 'rpm') r = ['deg/beat', 3, false];
  else if (u == 'Hz') r = ['per beat', 0.5, false];
  else if ((x = /^(.+)\/s$/.exec(u))) r = [x[1] + '/beat', 0.5, false];
  else if (u == 's') r = ['beats', 2, false];
  if (!r || r[2] != time) return v;
  const k = r[1], st = d.step * k;
  return Object.assign(v, {name: m[1] + '(' + r[0] + ')', min: d.min * k, max: d.max * k, step: st, def: d.def * k, k,
    help: d.help + ' Timing ' + (time ? 'Time: shown in seconds (a beat as 0.5 s).' : 'Tempo or Beats: shown per beat (0.5 s at 120 BPM).')});
}
// The view of preset p's slider j (as its timing shows it)
const viewOf = (p, j) => {
  const ef = S.effects[p.effect];
  return unitView(ef.params[j], ef.cycle ? p.timing : Math.min(p.timing, 1));
};

// Sliders by key, so a change pushed by the board moves them in place (no redraw). k: the shown
// value per value kept (unitView); 1 for most
let sliders = {};
// log: the range moves on a log scale (the input runs 0..1000; values snap to step)
function slider(label, min, max, step, val, fmt, onin, help, key, log) {
  const L = Math.log(max / min);
  const pos = log ? v => Math.round(Math.log(Math.max(min, Math.min(max, v)) / min) / L * 1000) : v => v;
  const val0 = log ? x => Math.min(max, Math.max(min, Math.round(min * Math.exp(x / 1000 * L) / step) * step)) : x => x;
  const o = h('output', {textContent: fmt(val)});
  const r = log ? h('input', {type: 'range', min: 0, max: 1000, step: 1, value: pos(val)}) : h('input', {type: 'range', min, max, step, value: val});
  r.oninput = () => { const v = +val0(+r.value).toFixed(6); o.textContent = fmt(v); onin(v); };
  if (key) sliders[key] = {r, o, fmt, k: 1, pos};
  return tip(h('div', {className: 'row'}, h('label', {textContent: label}), r, o), help);
}
function select(label, items, val, onch, help) {
  const s = h('select');
  items.forEach((t, i) => s.append(h('option', {value: i, textContent: t, selected: i == val})));
  s.onchange = () => onch(+s.value);
  return tip(h('div', {className: 'row'}, h('label', {textContent: label}), s), help);
}
// The palette picker: each palette drawn as its gradient with its name on top
const hexRgb = h => [1, 3, 5].map(i => parseInt(h.slice(i, i + 2), 16));
const palGrad = q => {
  const st = q.stops && q.stops.length == q.colors.length ? q.stops : evenStops(q.colors.length);
  const mids = q.mids && q.mids.length == q.colors.length - 1 ? q.mids : [];
  const parts = [];
  q.colors.forEach((c, j) => {
    parts.push(c + ' ' + (st[j] * 100).toFixed(1) + '%');
    // A midpoint: the board's curve. Above the middle that is a CSS colour hint's (f^k); below it
    // its mirror image (1 - (1-f)^k), which CSS can't draw: there, colour stops along the curve
    const m = mids[j];
    if (m != null && Math.abs(m - 0.5) > 1e-3 && j < q.colors.length - 1) {
      if (m > 0.5) parts.push(((st[j] + m * (st[j + 1] - st[j])) * 100).toFixed(1) + '%');
      else {
        const A = hexRgb(c), B = hexRgb(q.colors[j + 1]), k = Math.log(0.5) / Math.log(1 - m);
        for (let s = 1; s < 12; s++) {
          const f = s / 12, b = 1 - Math.pow(1 - f, k);
          const rgb = A.map((v, n) => Math.round(v + (B[n] - v) * b));
          parts.push('rgb(' + rgb.join(',') + ') ' + ((st[j] + f * (st[j + 1] - st[j])) * 100).toFixed(2) + '%');
        }
      }
    }
  });
  return 'linear-gradient(90deg,' + parts.join(',') + ')';
};
// The palette picker; a box may draw each palette its own way (BOX.palBg: LaserBoks, one round
// as the laser plays it)
function paletteSelect(label, val, onch, help) {
  return gradSelect(label, () => S.palettes.map(q => ({name: q.name, bg: BOX.palBg ? BOX.palBg(q) : palGrad(q)})), val, onch, help);
}
// A picker of gradient strips with a name on each: items [{name, bg}], or a function giving them
// (the palettes as they are now: an edited palette shows at once, in the face and the list).
// wrap.refresh() shows the face again (the palette editor calls it while a palette changes)
function gradSelect(label, items, val, onch, help) {
  const now = () => typeof items == 'function' ? items() : items;
  const wrap = h('div', {className: 'pdd'});
  const face = h('span', {className: 'g'});
  const btn = h('button', {type: 'button'}, face);
  btn.setAttribute('aria-haspopup', 'listbox');
  btn.setAttribute('aria-expanded', 'false');
  const show = v => { const q = now()[v]; face.textContent = q ? q.name : '?'; face.style.background = q ? q.bg : ''; };
  show(val);
  wrap.refresh = () => show(val);
  let list = null;
  const outside = e => { if (!wrap.contains(e.target)) close(); };
  const close = () => {
    if (!list) return;
    list.remove(); list = null;
    if (openMenu == wrap) openMenu = null;
    btn.setAttribute('aria-expanded', 'false');
    document.removeEventListener('pointerdown', outside, true);
    setTimeout(settle, 0);  // a redraw that waited for the list
  };
  const pick = v => { close(); btn.focus(); if (v != val) { val = v; show(v); onch(v); } };
  btn.onclick = () => {
    if (list) { close(); return; }
    list = h('ul', {role: 'listbox'});
    now().forEach((q, i) => {
      const g = h('span', {className: 'g', textContent: q.name});
      g.style.background = q.bg;
      const li = h('li', {role: 'option', tabIndex: -1, className: i == val ? 'sel' : ''}, g);
      li.setAttribute('aria-selected', i == val);
      li.onclick = () => pick(i);
      li.onkeydown = e => {
        if (e.key == 'Enter' || e.key == ' ') { e.preventDefault(); pick(i); }
        else if (e.key == 'ArrowDown') { e.preventDefault(); (li.nextSibling || li).focus(); }
        else if (e.key == 'ArrowUp') { e.preventDefault(); (li.previousSibling || li).focus(); }
        else if (e.key == 'Escape' || e.key == 'Tab') { close(); btn.focus(); }
      };
      list.append(li);
    });
    wrap.append(list);
    hideTip();
    openMenu = wrap;  // an open list counts as editing: redraws wait until it closes
    btn.setAttribute('aria-expanded', 'true');
    document.addEventListener('pointerdown', outside, true);
    const cur = list.children[val] || list.firstChild;
    if (cur) { cur.focus(); cur.scrollIntoView({block: 'nearest'}); }
  };
  btn.onkeydown = e => { if ((e.key == 'ArrowDown' || e.key == 'ArrowUp') && !list) { e.preventDefault(); btn.click(); } };
  wrap.append(btn);
  return tip(h('div', {className: 'row'}, h('label', {textContent: label}), wrap), help);
}
function field(label, input, help) { return tip(h('div', {className: 'row'}, h('label', {textContent: label}), input), help); }
const button = (text, help, props = {}) => tip(h('button', Object.assign({textContent: text}, props)), help);
const heading = (text, help) => tip(h('h2', {textContent: text}), help);
// A redraw that leaves the page where it was: the section heading at the top of the window stays at
// the same height on the screen, whatever changed above it (a new preset's card is taller or shorter)
function drawKept() {
  const app = document.getElementById('app');
  let anchor = null;
  for (const e of document.querySelectorAll('h2')) {
    const top = e.getBoundingClientRect().top;
    if (top <= innerHeight / 3 || !anchor) anchor = {text: e.textContent, top};
    if (top > innerHeight / 3) break;
  }
  if (app) app.style.minHeight = app.offsetHeight + 'px';  // the page keeps its height while it is rebuilt
  draw();
  if (app) app.style.minHeight = '';
  if (!anchor || scrollY == 0 && anchor.top > 0) return;
  const e = [...document.querySelectorAll('h2')].find(x => x.textContent == anchor.text);
  if (e) scrollBy(0, e.getBoundingClientRect().top - anchor.top);
}

// The settings from the board. When it can't be reached (restarting, network) this says so and
// tries again every 2 s, instead of leaving the page stuck.
const getJson = async u => { const r = await fetch(u); if (!r.ok) throw new Error(u + ': ' + r.status); return r.json(); };
let loading = null;  // one load at a time: a second ask waits for the one under way
function load() { return loading || (loading = loadOnce().finally(() => { loading = null; })); }
async function loadOnce() {
  for (;;) {
    try {
      const st = await getJson('/api/state');
      // The effects (names, ranges, help): cached by the browser under the table's fingerprint
      st.effects = await getJson('/api/effects?v=' + encodeURIComponent(st.effectsVersion || st.build));
      if (BOX.loadExtra) await BOX.loadExtra(st);
      S = st;
      drawKept();
      return;
    } catch (e) {
      const el = document.getElementById('status') || document.getElementById('app');
      if (el) el.textContent = 'Can’t reach ' + BOX.name + ' (' + e.message + '), trying again…';
      await new Promise(res => setTimeout(res, 2000));
    }
  }
}

// The preset list changed on the board: take its state
// A reply with the whole state: keep the effects (fetched once per build, not in the reply)
const useState = st => { S = Object.assign(st, {effects: S.effects}); drawKept(); };
const presetList = o => post('/api/presets', o).then(useState);

// The preset list (click plays) with Auto under it
function presetsSection() {
  const g = h('div', {className: 'presets'});
  S.presets.forEach((q, i) => {
    const b = button((i + 1) + '  ' + q.name + (q.changed ? ' •' : ''), q.name + ': ' + S.effects[q.effect].name + (q.changed ? ', unsaved changes' : '') + '.',
      {className: (i == S.current ? 'on' : '') + (q.auto === false ? ' out' : '')});
    b.onclick = () => switchPreset(i);
    g.append(b);
  });
  const add = button('+ Add', H.add, {className: 'add'});
  add.onclick = () => presetList({add: S.current});
  if (S.presets.length >= S.maxPresets) off(add, 'all ' + S.maxPresets + ' presets used.');
  g.append(add);
  return [heading('Presets', H.presets), g, autoRow()];
}

// The playing preset: name, place in the list, In Auto, effect, palette, the box's own rows
// (BOX.presetRows), timing, its sliders with the music's marks, Animations, Save / Revert
function presetCard() {
  const p = S.presets[S.current], ef = p && S.effects[p.effect];
  const card = h('div', {className: 'card', id: 'presetCard'});
  const nm = h('input', {type: 'text', value: p.name, maxLength: 19});
  nm.onchange = () => {
    if (p.savedName == null && nm.value != p.name && !p.fresh) p.savedName = p.name;
    if (nm.value == p.savedName) delete p.savedName;
    p.name = nm.value; post('/api/preset', {index: S.current, name: nm.value}); draw();
  };
  card.append(field('Name', nm, H.name));
  const earlier = button('◀ Earlier', H.earlier);
  earlier.onclick = () => presetList({move: S.current, to: S.current - 1});
  if (S.current == 0) off(earlier, 'already first.');
  const later = button('Later ▶', H.later);
  later.onclick = () => presetList({move: S.current, to: S.current + 1});
  if (S.current == S.presets.length - 1) off(later, 'already last.');
  const del = button('Delete', H.del);
  if (S.presets.length <= 1) off(del, 'the only preset.');
  let armed = null;
  del.onclick = () => {
    if (armed) { clearTimeout(armed); presetList({delete: S.current}); return; }
    del.textContent = 'Really delete?'; del.className = 'warn';
    armed = setTimeout(() => { armed = null; del.textContent = 'Delete'; del.className = ''; }, 3000);
  };
  card.append(h('div', {className: 'btns'}, earlier, later, del));
  const inAuto = h('input', {type: 'checkbox', checked: p.auto !== false});
  inAuto.onchange = () => { p.auto = inAuto.checked; post('/api/preset', {index: S.current, auto: inAuto.checked}); draw(); };
  card.append(field('Use in Auto', inAuto, H.inAuto));
  card.append(select(BOX.effectLabel || 'Effect', S.effects.map(e => e.name), p.effect, v =>
    post('/api/preset', {index: S.current, effect: v}).then(np => { S.presets[S.current] = np; draw(); }),
    ef.name + ': ' + ef.help + ' ' + H.effect));
  {  // what the music picks this preset for: its own characters, else its effect's
    const C = [[1, 'Calm'], [2, 'Flowing'], [4, 'Beat'], [8, 'Build'], [16, 'Hit']];
    const own = p.character || 0, bits = own || ef.character || 0;
    const chips = h('span', {className: 'chips'});
    charChips.length = 0;
    C.forEach(([bit, name]) => {
      const c = button(name, H.character, {className: (bits & bit) ? 'chip on' : 'chip'});
      charChips.push([c, bit]);
      if (!own) c.style.opacity = (bits & bit) ? '.6' : '';  // from the effect: not set by hand yet
      c.onclick = () => {
        let nb = bits ^ bit;
        if (nb == (ef.character || 0)) nb = 0;  // the same as the effect's: back to following it
        p.character = nb; markChanged(S.current);
        post('/api/preset', {index: S.current, character: nb}); draw();
      };
      chips.append(c);
    });
    card.append(tip(h('div', {className: 'row'}, h('label', {textContent: 'Character'}), chips), H.character));
    card.append(slider('Follow the music', 0, 3, 0.05, p.follow != null ? p.follow : 1, v => Math.round(v * 100) + '%',
      v => { p.follow = v; markChanged(S.current); throttle('pf', () => post('/api/preset', {index: S.current, follow: v})); }, H.presetFollow));
  }
  card.append(paletteSelect('Palette', p.palette, v => {
    p.palette = v; post('/api/preset', {index: S.current, palette: v}); }, H.palette + (BOX.paletteNote ? BOX.paletteNote() : '')));
  if (BOX.presetRows) card.append(...BOX.presetRows(p, ef));
  // Timing: tempo and beat come from Ableton Link (or the board's own clock when it is disabled).
  // In beats, the effect's cycle (a band, a revolution, ...) takes 1, 2, 4 ... 64 beats and the
  // speed slider is replaced by that choice.
  // Beats is always in the list; for an effect with no cycle it can't be picked, and says why
  const modes = BOX.timingModes ? BOX.timingModes(ef) : ['Time', 'Time, follow tempo', 'Beats'];
  const timing = ef.cycle ? p.timing : Math.min(p.timing, 1);
  const inBeats = timing == 2;
  const noCycle = ef.name + ' has no cycle to fit to the beat.';
  const tRow = select('Timing', modes, timing, v => {
    p.timing = v; post('/api/preset', {index: S.current, timing: v}); draw(); }, H.timing + (ef.cycle ? '' : ' No Beats: ' + noCycle));
  if (!ef.cycle) tRow.querySelector('option[value="2"]').disabled = true;
  card.append(tRow);
  const sp = ef.params[ef.speedParam], top = sp && /\(beats/.test(sp.name) ? sp.max : 64;  // a speed in beats: up to its top
  const beats = [1, 2, 4, 8, 16, 32, 64].filter(b => b <= top + 1e-3)
    .map(b => b + ' beat' + (b > 1 ? 's' : '') + (b >= 4 ? ' (' + b / 4 + ' bar' + (b > 4 ? 's' : '') + ')' : ''));
  const bRow = select('Beats per ' + (ef.cycle || 'cycle'), beats, p.beatsExp, v => {
    p.beatsExp = v; post('/api/preset', {index: S.current, beatsExp: v}); }, H.beats + (ef.cycle ? ' Here a cycle is one ' + ef.cycle + '.' : ''));
  const rev = h('input', {type: 'checkbox', checked: p.reverse});
  rev.onchange = () => { p.reverse = rev.checked; post('/api/preset', {index: S.current, reverse: rev.checked}); };
  const rRow = field('Reverse', rev, H.reverse);
  if (!inBeats) for (const r of [bRow, rRow]) off(r, ef.cycle ? 'Timing is not Beats.' : noCycle);
  card.append(bRow, rRow);
  if (BOX.afterTiming) card.append(...BOX.afterTiming(p, ef, inBeats));
  const motions = p.motions || [];
  const rows = [], moved = j => motions.some(mo => mo.target == j + 1);
  ef.params.forEach((d0, j) => {
    const by = motions.findIndex(mo => mo.target == j + 1);
    const d = viewOf(p, j), num = v => +v.toFixed(decimals(d.step));  // as the timing shows it
    const row = slider(d.name, d.min, d.max, d.step, p.params[j] * d.k,
      v => v.toFixed(decimals(d.step)),
      u => {
        const v = u / d.k;  // kept in the box's own unit
        p.params[j] = v; paramDeps(); topsFollow(); markChanged(S.current);
        if (BOX.sendParam) BOX.sendParam(p, j, v, d0);
        else throttle('p' + j, () => post('/api/preset', {index: S.current, params: p.params}));
      },
      d.help + ' (' + num(d.min) + ' to ' + num(d.max) + ', default ' + num(d.def) + ')' +
        (by >= 0 ? ' Animation ' + (by + 1) + ' moves it.' : ''), 'p' + j, d.log);
    sliders['p' + j].k = d.k;
    if (by >= 0) { row.classList.add('moving'); off(row, 'Animation ' + (by + 1) + ' moves it.'); }
    else if (inBeats && j == ef.speedParam) off(row, 'Timing is Beats: Beats per ' + ef.cycle + ' sets the speed.');
    musicMarks(row, p, j, d);
    rows[j] = row;
    card.append(row);
  });
  // A slider whose top depends on another (maxPer: max / that slider's value, e.g. Drift's arc
  // length up to 360 / arcs; maxOf: that slider's value, e.g. Piano's key up to the keys): its top follows, and a value above it shows at the top (the box
  // draws it so too); the value itself stays
  function topsFollow() {
    ef.params.forEach((d0, j) => {
      const s = sliders['p' + j];
      if ((d0.maxPer == null && d0.maxOf == null) || !s) return;
      const top = d0.maxOf != null ? Math.max(d0.min, Math.min(d0.max, p.params[d0.maxOf]))  // up to that slider's value
        : d0.max / Math.max(1, p.params[d0.maxPer]), v = Math.min(p.params[j], top);
      s.r.max = top * s.k;
      if (!(held && document.activeElement == s.r)) s.r.value = v * s.k;
      s.o.textContent = s.fmt(v * s.k);
    });
  }
  topsFollow();
  // Sliders that only count for one setting of another (BOX.paramDeps: greyed while it is the other way)
  paramDeps = BOX.paramDeps ? BOX.paramDeps(ef, p, rows, moved) : () => {};
  paramDeps();
  if (BOX.afterSliders) card.append(...BOX.afterSliders(p, ef));
  motions.forEach((mo, m) => card.append(motionEditor(p, ef, mo, m)));
  const reset = button('Reset parameters', H.reset);
  reset.onclick = () => { p.params = ef.params.map(d => d.def); p.changed = true; post('/api/preset', {index: S.current, params: p.params}); draw(); };
  const asNew = p.savedName != null;
  const save = button(asNew ? 'Save as new •' : p.changed ? 'Save •' : 'Saved', asNew ? H.saveAsNew : H.save,
    {className: p.changed || asNew ? 'on' : ''});
  if (!p.changed && !asNew) off(save, 'no changes.');
  save.onclick = () => post('/api/preset', {index: S.current, save: true}).then(np => {
    if (np.savedAs != null) { S.current = np.savedAs; load(); return; }  // a new preset: the list changed
    S.presets[S.current] = np; draw();
  });
  saveBtn = save;
  const revert = button('Revert', H.revert);
  if (!p.changed) off(revert, 'no changes.');
  revertBtn = revert;
  revert.onclick = () => post('/api/preset', {index: S.current, revert: true}).then(np => { S.presets[S.current] = np; draw(); });
  card.append(h('div', {className: 'btns'}, save, revert, reset));
  return [heading('Preset ' + (S.current + 1), H.presets), card];
}

// Each section folds under its heading; this browser remembers which (a convenience: the page
// works the same without storage). The key is the heading without numbers ("Preset 3" -> "Preset").
// Sub-headings (.sub, a card's long lists) fold what follows them in their card, folded until opened.
let folded = null;
const foldKey = () => BOX.name.toLowerCase() + '.folded';
function applyFolds(app) {
  if (!folded) try { folded = JSON.parse(localStorage.getItem(foldKey()) || '{}') || {}; } catch (e) { folded = {}; }
  const saveFolds = () => { try { localStorage.setItem(foldKey(), JSON.stringify(folded)); } catch (e) {} };
  let key = null, head = null;
  for (const el of [...app.children]) {
    if (el.dataset.nofold != null) { key = null; head = null; continue; }  // ends the section above it
    if (el.tagName == 'H2') {
      head = el;
      key = el.textContent.replace(/[0-9]+/g, '').trim();
      el.classList.toggle('folded', !!folded[key]);
      el.setAttribute('role', 'button');
      el.tabIndex = 0;
      el.setAttribute('aria-expanded', folded[key] ? 'false' : 'true');
      const k = key;
      const toggle = () => {
        folded[k] = !folded[k];
        if (!folded[k]) delete folded[k];
        saveFolds();
        applyFolds(app);
        if (BOX.afterFold) BOX.afterFold();
      };
      el.onclick = toggle;
      el.onkeydown = e => { if (e.key == 'Enter' || e.key == ' ') { e.preventDefault(); toggle(); } };
    } else if (key) {
      el.hidden = !!folded[key];
    }
  }
  for (const sb of app.querySelectorAll('.sub')) {
    const k = 'sub:' + sb.textContent.trim();
    const isFolded = folded[k] !== false;
    sb.classList.toggle('folded', isFolded);
    sb.setAttribute('role', 'button');
    sb.tabIndex = 0;
    sb.setAttribute('aria-expanded', isFolded ? 'false' : 'true');
    const toggle = () => { if (folded[k] === false) delete folded[k]; else folded[k] = false; saveFolds(); applyFolds(app); };
    sb.onclick = toggle;
    sb.onkeydown = e => { if (e.key == 'Enter' || e.key == ' ') { e.preventDefault(); toggle(); } };
    for (let n = sb.nextElementSibling; n && !n.classList.contains('sub'); n = n.nextElementSibling) n.hidden = isFolded;
  }
}

// ---- Motions: the same shapes as the board (store.cpp, motionShape)
const SHAPES = ['Sine', 'Linear', 'Ease in-out', 'Hold at ends', 'Overshoot', 'Bounce', 'Random slide', 'Min max', 'Random jump', 'Sawtooth', 'Pulse'];
// Random's value for half-cycle n of motion m: the board's hash (store.cpp, randomAt)
function randomAt(n, m) {
  let x = (Math.imul(n >>> 0, 2654435761) + Math.imul(m, 40503) + 12345) >>> 0;
  x = Math.imul(x ^ (x >>> 16), 0x7feb352d) >>> 0;
  x = Math.imul(x ^ (x >>> 15), 0x846ca68b) >>> 0;
  x = (x ^ (x >>> 16)) >>> 0;
  return (x >>> 8) / 16777216;
}
function motionShape(s, ph, cycle = 0, m = 0) {
  ph -= Math.floor(ph);
  const easeIO = x => x < 0.5 ? 4 * x * x * x : 1 - Math.pow(-2 * x + 2, 3) / 2;
  if (s == 7) return ph < 0.5 ? 0 : 1;
  if (s == 9) return ph;  // Sawtooth: From to To, then straight back
  if (s == 10) return (1 - Math.exp(-4 * ph)) / (1 - Math.exp(-4));  // Pulse: From at once, settling to To
  if (s == 8) return randomAt((cycle * 2 + (ph < 0.5 ? 0 : 1)) >>> 0, m);
  if (s == 6) {
    const n = (cycle * 2 + (ph < 0.5 ? 0 : 1)) >>> 0, u = ph < 0.5 ? ph * 2 : ph * 2 - 1;
    const a = randomAt((n - 1) >>> 0, m), b = randomAt(n, m);
    return a + (b - a) * easeIO(u);
  }
  const bounceOut = t => { const n = 7.5625, d = 2.75;
    if (t < 1 / d) return n * t * t;
    if (t < 2 / d) { t -= 1.5 / d; return n * t * t + 0.75; }
    if (t < 2.5 / d) { t -= 2.25 / d; return n * t * t + 0.9375; }
    t -= 2.625 / d; return n * t * t + 0.984375; };
  const ease = x => x < 0.5 ? 4 * x * x * x : 1 - Math.pow(-2 * x + 2, 3) / 2;
  if (s == 0) return 0.5 - 0.5 * Math.cos(2 * Math.PI * ph);
  if (s == 5) return ph < 0.5 ? bounceOut(2 * ph) : 1 - bounceOut(2 * ph - 1);
  const x = ph < 0.5 ? 2 * ph : 2 - 2 * ph;
  if (s == 1) return x;
  if (s == 2) return ease(x);
  if (s == 3) return ease(Math.min(1, Math.max(0, (x - 0.15) / 0.7)));
  const c = 1.70158 * 1.525;
  return x < 0.5 ? (4 * x * x * ((c + 1) * 2 * x - c)) / 2 : ((2 * x - 2) * (2 * x - 2) * ((c + 1) * (2 * x - 2) + c) + 2) / 2;
}
// One there-and-back as a drawing: left = start, top = To, bottom = From
function curve(mo) {
  const ns = 'http://www.w3.org/2000/svg', svg = document.createElementNS(ns, 'svg');
  svg.setAttribute('viewBox', '0 0 200 44'); svg.setAttribute('preserveAspectRatio', 'none'); svg.classList.add('curve');
  let d = '';
  // Random slide and Random jump: three cycles, to show them wander; Sawtooth: two, to show the jump back
  const span = mo.shape == 6 || mo.shape == 8 ? 3 : (mo.shape == 9 ? 2 : 1);
  for (let k = 0; k <= 200; k++) { const x = k / 200 * span + mo.phase; const y = motionShape(mo.shape, x, Math.floor(x), 0); d += (k ? 'L' : 'M') + k + ' ' + (36 - y * 28).toFixed(1); }
  for (const y of [8, 36]) { const l = document.createElementNS(ns, 'line'); l.setAttribute('x1', 0); l.setAttribute('x2', 200); l.setAttribute('y1', y); l.setAttribute('y2', y); svg.append(l); }
  const path = document.createElementNS(ns, 'path'); path.setAttribute('d', d); svg.append(path);
  return svg;
}
// A slider's map (the box's slider_map.h): what the music does to it, on the slider itself.
//   the ♪ select under its name: the source (Off, Auto = the slider's rule, or any music source),
//     and with Event the steps (any value, or that many places at random or in turn)
//   two ▲ under the track: the target range (where the slider goes; dimmed: the rule's, about the
//     preset's value; drag to set; double-click: back to the rule's)
//   a thin line over the track: the source range (two marks; drag) and the signal now (the dot)
const mapClick = [];  // per slider: when its ▲ was last pressed (double click)
const mapDots = [];  // per slider: the dot, moved by the status (S.music.sig)
const charChips = [];  // the preset's character buttons and their bits (lit while the music plays it for them)
function musicMarks(row, p, j, d) {
  const mp = (p.maps || [])[j];
  if (!mp) return;
  mapMarks(row, mp, d, j, o => { markChanged(S.current); post('/api/preset', Object.assign({index: S.current, map: j}, o))
    .then(np => { if (np && np.maps) { p.maps = np.maps; S.presets[S.current] = Object.assign(S.presets[S.current], {maps: np.maps}); draw(); } }); });
}
// The box's brightness: Music in's map on it (a slider row; key: where its dot lives)
function levelMarks(row, d) {
  const mp = (S.music || {}).levelMap;
  if (!row || !mp) return;
  row.querySelectorAll('select.mus').forEach(e => e.remove());  // drawn again (a fixed row on some boxes)
  const old = row.querySelector('.lim');
  if (old) old.replaceWith(old.querySelector('input[type=range]'));
  mapMarks(row, mp, d, 'level', o => post('/api/music', {levelMap: o}).then(r => {
    const m = r && (r.music || r);
    if (m && m.levelMap) { S.music.levelMap = m.levelMap; levelMarks(row, d); }
  }), H.levelSource);
}
// One slider's map controls (see above); key: its place in mapDots/mapClick; send: posts a change
function mapMarks(row, mp, d, j, send, help) {
  const label = row.querySelector('label'), r = row.querySelector('input[type=range]');
  if (!label || !r) return;
  const src = h('select', {className: 'mus'});
  const noRule = mp.auto == 255;  // no rule for this slider: Auto is the same as Off, so only Off is offered
  const opts = [[255, 'Off']].concat(noRule ? [] : [[254, 'Auto: ' + MUSIC_SOURCES[mp.auto].replace(/ \(.*/, '')]])
    .concat(MUSIC_ORDER.map(i => [i, MUSIC_SOURCES[i]]));
  opts.forEach(([v, t]) => src.append(h('option', {value: v, textContent: '\u2002\u266a ' + t + '\u2002'})));  // room in the open list (Chrome ignores option padding)
  src.value = noRule && mp.source == 254 ? 255 : mp.source;
  src.onchange = () => send({source: +src.value});
  tip(src, help || H.mapSource);
  label.append(src);
  const eff = mp.source == 254 ? mp.auto : mp.source;
  if (eff == 8) {  // Event: how it jumps
    const st = h('select', {className: 'mus'});
    [[0, 'any value'], [2, '2 steps'], [4, '4 steps'], [8, '8 steps'], [130, '2 in turn'], [132, '4 in turn'], [136, '8 in turn']]
      .forEach(([v, t]) => st.append(h('option', {value: v, textContent: ' ' + t + ' '})));
    st.value = mp.steps;
    st.onchange = () => send({source: eff, steps: +st.value});  // setting steps makes the source its own
    tip(st, H.mapSteps);
    label.append(st);
  }
  if (eff == 255) return;
  const wrap = h('div', {className: 'lim'});
  r.replaceWith(wrap);
  wrap.append(r);
  const dk = d.k || 1;
  const frac = d.log ? v => Math.log(v / d.min) / Math.log(d.max / d.min) : v => (v - d.min) / (d.max - d.min);
  const unfrac = f => d.log ? d.min * Math.exp(f * Math.log(d.max / d.min)) : d.min + f * (d.max - d.min);
  const tgt = [mp.from * dk, mp.to * dk];
  const mk = k => {
    const m = h('span', {className: 'mk' + (mp.set ? ' set' : ''), textContent: '\u25b2'});
    const place = () => {
      m.style.left = Math.min(100, Math.max(0, frac(tgt[k]) * 100)) + '%';
      m.title = (k ? 'Music to: ' : 'Music from: ') + tgt[k].toFixed(decimals(d.step)) + (mp.set ? '' : ' (the rule\u2019s)') + ' \u2014 drag; double-click: the rule\u2019s';
    };
    m.onpointerdown = ev => {
      ev.preventDefault();
      const now = performance.now();  // a double click: back to the rule's (the page redraws between clicks)
      if (now - (mapClick[j] || 0) < 400) { mapClick[j] = 0; send({reset: true}); return; }
      mapClick[j] = now;
      m.setPointerCapture(ev.pointerId);
      let moved = false;
      m.onpointermove = e2 => {
        const bb = wrap.getBoundingClientRect();
        tgt[k] = Math.round(unfrac(Math.min(1, Math.max(0, (e2.clientX - bb.left) / bb.width))) / d.step) * d.step;
        moved = true;
        place();
      };
      m.onpointerup = () => { m.onpointermove = m.onpointerup = null; if (moved) send({from: tgt[0] / dk, to: tgt[1] / dk}); };
    };
    place();
    return m;
  };
  // the source range and the signal: a thin line over the track
  const line = h('div', {className: 'src'});
  const lo = [mp.lo / 255, mp.hi / 255];
  const sm = k => {
    const m = h('span', {className: 'sm'});
    const place = () => { m.style.left = lo[k] * 100 + '%'; m.title = (k ? 'Signal top: ' : 'Signal bottom: ') + lo[k].toFixed(2) + ' (drag)'; };
    m.onpointerdown = ev => {
      m.setPointerCapture(ev.pointerId);
      let moved = false;
      m.onpointermove = e2 => {
        const bb = line.getBoundingClientRect();
        lo[k] = Math.round(Math.min(1, Math.max(0, (e2.clientX - bb.left) / bb.width)) * 100) / 100;
        place();
        moved = true;
      };
      m.onpointerup = () => { m.onpointermove = m.onpointerup = null; if (moved) send({lo: Math.round(lo[0] * 255), hi: Math.round(lo[1] * 255)}); };
      ev.preventDefault();
    };
    place();
    return m;
  };
  const dot = h('span', {className: 'dot'});
  line.append(sm(0), sm(1), dot);
  mapDots[j] = dot;
  wrap.append(line, mk(0), mk(1));
}

// The music sources in the order of use: the levels first, then the drums, the song's shape, the clock, the rest
const MUSIC_ORDER = [28, 29, 20, 21, 22, 23, 2, 3, 4, 0, 1, 9, 7, 5, 6, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 8, 24, 25, 26, 27];
const MUSIC_SOURCES = ['Intensity', 'Build', 'Kick', 'Snare', 'Hat', 'Beat (through each beat)', 'Bar (through each bar)',
  'Section (breakdown 0 … full 1)', 'Event (a new value on each event)', 'Drop (a hit on each drop)', 'Phrase (through each phrase)',
  'Countdown (8 bars to the next event)', 'Fill-in (a change is coming)', 'Vocals (on / off)', 'Energy (rekordbox)', 'Next energy (rekordbox)',
  'Role (this box: off … lead)', 'Vibe (mood ring)', 'Tempo (60 … 180 BPM)', 'Stop (the stopped bar)',
  'Volume', 'Low', 'Mid', 'High', 'Drums (stem)', 'Bass (stem)', 'Other (stem)', 'Vocal level (stem)', 'Playing (1 while a track plays)', 'Avg volume (over 5 s)'];
function motionEditor(p, ef, mo, m) {
  const send = o => post('/api/preset', Object.assign({index: S.current, motion: m}, o));
  const box = h('div', {className: 'motion'});
  box.append(select('Animation ' + (m + 1), ['Off'].concat(ef.params.map((d, j) => viewOf(p, j).name)), mo.target, v => {
    mo.target = v;
    if (v) { const d = ef.params[v - 1]; mo.from = d.min; mo.to = d.max; }
    send({target: v, from: mo.from, to: mo.to}); draw();
  }, H.motion));
  // A motion that is Off shows only its selector: picking a slider is what brings its settings
  if (!mo.target || mo.target > ef.params.length) return box;
  const d = viewOf(p, mo.target - 1), fmt = v => v.toFixed(decimals(d.step));  // shown as the slider is
  const pic = h('div');
  const repaint = () => pic.replaceChildren(curve(mo));
  const byMusic = mo.music != null && mo.music >= 0;
  box.append(select('Period in', ['Seconds', 'Beats', 'Music'], byMusic ? 2 : mo.inBeats ? 1 : 0, v => {
    if (v == 2) { mo.music = 20; mo.phase = 0; mo.seconds = 1; send({music: 20, phase: 0, seconds: 1}); }  // Volume, the whole signal, to start
    else { mo.music = -1; mo.inBeats = v == 1; send({music: -1, inBeats: mo.inBeats}); }
    draw(); }, H.periodIn));
  const ORDER = MUSIC_ORDER;
  if (!byMusic) box.append(select('Shape', SHAPES, mo.shape, v => { mo.shape = v; send({shape: v}); repaint(); }, H.shape));
  const srcRow = select('Music source', ORDER.map(i => MUSIC_SOURCES[i]), byMusic ? Math.max(0, ORDER.indexOf(mo.music)) : 0,
    v => { mo.music = ORDER[v]; send({music: mo.music}); }, H.musicSource);
  if (!byMusic) off(srcRow, 'Period in is not Music.');
  box.append(srcRow);
  const secRow = slider('Period (s)', 0.5, 120, 0.5, mo.seconds, v => v.toFixed(1), v => { mo.seconds = v; throttle('ms' + m, () => send({seconds: v})); }, H.periodSec);
  const beats = [1, 2, 4, 8, 16, 32, 64].map(b => b + ' beat' + (b > 1 ? 's' : '') + (b >= 4 ? ' (' + b / 4 + ' bar' + (b > 4 ? 's' : '') + ')' : ''));
  const beatRow = select('Period (beats)', beats, mo.beatsExp, v => { mo.beatsExp = v; send({beatsExp: v}); }, H.periodBeats);
  if (byMusic) {  // mapped as MadMapper maps a signal: source range, target range, toggle, filter, curve
    musicMapping(box, mo, m, d, send);
    return box;
  }
  off(mo.inBeats ? secRow : beatRow, 'Period in is ' + (mo.inBeats ? 'Beats.' : 'Seconds.'));
  box.append(secRow, beatRow);
  box.append(slider('From', d.min, d.max, d.step, mo.from * d.k, fmt, u => { const v = u / d.k; mo.from = v; throttle('mf' + m, () => send({from: v})); }, H.from, null, d.log));
  box.append(slider('To', d.min, d.max, d.step, mo.to * d.k, fmt, u => { const v = u / d.k; mo.to = v; throttle('mt' + m, () => send({to: v})); }, H.to, null, d.log));
  box.append(slider('Phase', 0, 1, 0.01, mo.phase, v => v.toFixed(2), v => { mo.phase = v; repaint(); throttle('mp' + m, () => send({phase: v})); }, H.phase));
  repaint();
  box.append(tip(pic, H.shape));
  return box;
}
// The moved sliders follow their motions on screen: the board pushes each motion's phase and rate
// once a second with the status, and the page carries it on between pushes
let motionClock = {t: 0, m: []};
function animateMotions() {
  requestAnimationFrame(animateMotions);
  const p = S && S.presets[S.current];
  if (!p || !p.motions) return;
  const ef = S.effects[p.effect];
  p.motions.forEach((mo, m) => {
    if (!mo.target || mo.target > ef.params.length) return;
    const s = sliders['p' + (mo.target - 1)], clock = motionClock.m[m];
    if (!s || !clock) return;
    const d = ef.params[mo.target - 1];
    if (mo.music != null && mo.music >= 0) {  // by the music: played back from the box's recording, a second behind
      const d = ef.params[mo.target - 1];
      const rec = clock[3], res = clock[4];  // 20 a second: the signal and the result (0..255)
      let raw = clock[0], f;
      if (rec && rec.length) {
        const k = Math.min(rec.length - 1, Math.floor((performance.now() - motionClock.t) / 50));
        raw = rec[k] / 255;
        f = res[k] / 255;
        const H = traceHist[m] || (traceHist[m] = {k: -1, t: 0, src: [], tgt: []});
        if (H.t != motionClock.t || H.k != k) {  // a new sample: into the graphs
          H.t = motionClock.t; H.k = k;
          const v0 = Math.min(d.max, Math.max(d.min, mo.from + (mo.to - mo.from) * f));
          const tl0 = typeof targetLines != 'undefined' && targetLines[m];
          H.src.push(raw);
          H.tgt.push(tl0 ? (v0 * tl0.k - tl0.lo) / (tl0.hi - tl0.lo) : f);
          if (H.src.length > 100) { H.src.shift(); H.tgt.shift(); }
          if (signalLines[m]) traceDraw(signalLines[m].graph, H.src);
          if (tl0) traceDraw(tl0.graph, H.tgt);
        }
      } else {  // no recording (not yet): the mapping worked out here, from the value now
        const lo = mo.phase || 0, hi = mo.seconds != null && mo.seconds <= 1 ? mo.seconds : 1;
        f = hi > lo + 1e-4 ? Math.min(1, Math.max(0, (raw - lo) / (hi - lo))) : (raw >= lo ? 1 : 0);
        if (mo.curve) f = Math.pow(f, Math.pow(2, mo.curve / 4));
        if (mo.toggle) f = f >= 0.5 ? 1 : 0;
      }
      if (signalLines[m] && signalLines[m].now.isConnected) signalLines[m].now.style.left = Math.min(1, Math.max(0, raw)) * 100 + '%';
      const v = Math.min(d.max, Math.max(d.min, mo.from + (mo.to - mo.from) * f));
      const tl = typeof targetLines != 'undefined' && targetLines[m];  // the Target range's live line (mapping.js)
      if (tl && tl.now.isConnected) tl.now.style.left = Math.min(1, Math.max(0, (v * tl.k - tl.lo) / (tl.hi - tl.lo))) * 100 + '%';
      s.r.value = s.pos(v * s.k); s.o.textContent = s.fmt(v * s.k) + ' \u266a'; return;
    }
    const t = clock[0] + (performance.now() - motionClock.t) / 1000 * clock[1];  // phase, carried on
    const cycle = (clock[2] || 0) + Math.floor(t);
    let v = Math.min(d.max, Math.max(d.min, mo.from + (mo.to - mo.from) * motionShape(mo.shape, t, cycle, m)));
    if (d.step >= 1) v = Math.round(v);
    s.r.value = s.pos(v * s.k); s.o.textContent = s.fmt(v * s.k);
  });
  {  // the character buttons light up while the music plays this preset for them
    const bits = (S.music || {}).charBits || 0;
    charChips.forEach(([c, bit]) => c.isConnected && c.classList.toggle('live', !!(bits & bit)));
  }
  // The sliders the maps move: played back from the box's recording, a second behind (20 a second);
  // once the music lets go they go back to the preset's own value
  const animated = new Set(p.motions.filter(mo => mo.target && mo.target <= ef.params.length).map(mo => mo.target - 1));
  const lv = BOX.levelSlider && sliders[BOX.levelSlider.key];
  if (lv) playMap(lv, BOX.levelSlider, mapDots.level, mapClock.lv, () => BOX.levelSlider.value());
  ef.params.forEach((d, j) => {
    const s = sliders['p' + j];
    if (!s || animated.has(j)) return;
    playMap(s, d, mapDots[j], mapClock.tr[j], () => p.params[j]);
  });
}
// A slider moved by its map: the recording played back a second behind; base(): its own value
function playMap(s, d, dot, rec, base) {
  {
    if (!rec || !rec[0].length) {
      if (dot && dot.isConnected) dot.style.display = 'none';
      if (s.driven && performance.now() - mapClock.t > 1500) {
        s.driven = false; s.r.value = s.pos(base() * s.k); s.o.textContent = s.fmt(base() * s.k);
      }
      return;
    }
    const k = Math.min(rec[0].length - 1, Math.floor((performance.now() - mapClock.t) / mapClock.dt * rec[0].length));  // spread over the status interval
    if (dot && dot.isConnected) { dot.style.display = ''; dot.style.left = rec[0][k] / 2.55 + '%'; }
    if (document.activeElement == s.r) return;  // being dragged: the user's hand wins
    let v = d.min + (d.max - d.min) * rec[1][k] / 255;
    if (d.step >= 1) v = Math.round(v);
    s.r.value = s.pos(v * s.k); s.driven = true;
    s.o.textContent = s.fmt(v * s.k) + ' \u266a';
  }
}
let mapClock = {t: 0, dt: 1000, tr: [], lv: null};  // the maps' recordings (status) and when they came
requestAnimationFrame(animateMotions);

// Where each colour sits, 0..1: the palette's own, or evenly spaced
const evenStops = n => Array.from({length: n}, (_, j) => n > 1 ? j / (n - 1) : 0);
const isEven = s => s.every((v, j) => Math.abs(v - (s.length > 1 ? j / (s.length - 1) : 0)) < 1e-3);
function autoRow() {
  const A = S.auto || {};
  const send = o => { Object.assign(A, o); post('/api/auto', o); };
  const onb = button(A.enabled ? 'Auto on' : 'Auto off', H.auto, {className: A.enabled ? 'on' : ''});
  onb.onclick = () => { send({enabled: !A.enabled}); draw(); };
  const mode = tip(h('select'), H.autoEvery);
  ['Every … seconds', 'Every … bars'].forEach((l, k) => mode.append(h('option', {value: k, textContent: l, selected: (A.inBars ? 1 : 0) == k})));
  mode.onchange = () => { send({inBars: mode.value == 1}); draw(); };
  // Seconds and bars both stay on the page; the one not in use is greyed
  const bars = h('select');
  [1, 2, 4, 8, 16, 32, 64].forEach((b, k) => bars.append(h('option', {value: k, textContent: b + ' bar' + (b > 1 ? 's' : ''), selected: A.barsExp == k})));
  bars.onchange = () => send({barsExp: +bars.value});
  const secs = h('input', {type: 'number', min: 2, max: 3600, step: 1, value: A.seconds});
  secs.onchange = () => send({seconds: Math.max(2, Math.min(3600, +secs.value || 60))});
  const secsBox = tip(h('span', {}, secs, ' s'), H.autoEvery), barsBox = tip(h('span', {}, bars), H.autoEvery);
  off(A.inBars ? secsBox : barsBox, 'Auto counts in ' + (A.inBars ? 'bars.' : 'seconds.'));
  const amount = h('span', {}, secsBox, ' ', barsBox);
  const order = tip(h('select'), H.autoOrder);
  ['In order', 'Shuffle'].forEach((l, k) => order.append(h('option', {value: k, textContent: l, selected: (A.shuffle ? 1 : 0) == k})));
  order.onchange = () => send({shuffle: order.value == 1});
  const row = h('div', {className: 'auto'}, onb, mode, amount, order, h('span', {className: 'hint', id: 'autoLeft'}));
  if (!BOX.switchFade) return h('div', {}, row);  // a box that cuts between presets
  const fade = slider('Switch fade (beats)', 0, 4, 0.25, A.fade != null ? A.fade : 3, v => v ? v.toFixed(2) : 'cut',
    v => { A.fade = v; throttle('fade', () => post('/api/auto', {fade: v})); }, H.switchFade);
  return h('div', {}, row, fade);
}

// ==== Palettes: the list, edited in place. LaserBoks' flat rows with small pills, beamLED's
// colour stops and midpoints. Palettes with a mode (how a round plays) and a vibe (what the music
// picks them for) show those on a second row, with one round as it plays.
const MODES_PAL = [['There & back', 'first to last, then back the same way'], ['Loop', 'first to last, the last blending back into the first'],
  ['As is', 'first to last, then straight back to the first']];
// The mood ring (music_block.h): positions 0..255 once round, the director's vibe is one of them.
// Each palette fits a stretch of it, from .. to clockwise; [0, 255] is the whole ring
const VIBES = [['Calm', 0, '#7fd6c2'], ['Fresh', 16, '#9be36b'], ['Warm', 32, '#ffb347'], ['Euphoric', 64, '#ff5fd2'],
  ['Energetic', 96, '#ff7a1a'], ['Intense', 128, '#e0102a'], ['Moody', 160, '#7b3fa0'], ['Dark', 192, '#262a78'],
  ['Dreamy', 224, '#9a8cff']];
const ringGrad = 'linear-gradient(90deg,' + VIBES.map(v => v[2] + ' ' + (v[1] / 2.56).toFixed(1) + '%').join(',') + ',' + VIBES[0][2] + ' 100%)';
const ringDist = (a, b) => { const d = (a - b) & 255; return d > 128 ? 256 - d : d; };
const vibeName = pos => VIBES.reduce((best, v) => ringDist(pos, v[1]) < ringDist(pos, best[1]) ? v : best)[0];
const stretchText = v => ((v[1] - v[0]) & 255) == 255 ? 'the whole ring' : vibeName(v[0]) == vibeName(v[1]) ? vibeName(v[0]) : vibeName(v[0]) + ' to ' + vibeName(v[1]);
// The strip above a palette's colour bar: the ring, the stretch it fits lit (two ▼ bookmarks to
// drag; past an end wraps round; double-click: the whole ring), the director's vibe as a line
function vibeStrip(q, send) {
  if (!Array.isArray(q.vibe) || q.vibe.length != 2) q.vibe = [0, 255];
  const ring = tip(h('div', {className: 'ring'}), H.palVibe);
  ring.style.background = ringGrad;
  const offs = [h('div', {className: 'off'}), h('div', {className: 'off'})];
  const now = h('div', {className: 'now'});
  const at = p => (p / 2.56) + '%';
  const marks = [0, 1].map(k => h('span', {className: 'bm', textContent: '\u25bc'}));
  const paint = () => {
    const [f, t] = q.vibe, whole = ((t - f) & 255) == 255;
    // the part not covered: from to + 1 to from - 1, in up to two pieces
    offs.forEach(o => o.style.display = 'none');
    if (!whole) {
      const a = (t + 1) & 255, b = (f - 1) & 255, parts = a <= b ? [[a, b]] : [[a, 255], [0, b]];
      parts.forEach(([x, y], n) => { const o = offs[n]; o.style.display = ''; o.style.left = at(x); o.style.width = at(y - x + 1); });
    }
    marks.forEach((m, k) => { m.style.left = at(q.vibe[k] + 0.5); m.title = (k ? 'To: ' : 'From: ') + vibeName(q.vibe[k]); });
    ring.dataset.tip = H.palVibe + ' Fits: ' + stretchText(q.vibe) + '.';
  };
  const posAt = x => { const r = ring.getBoundingClientRect(); return ((Math.round((x - r.left) / r.width * 256) % 256) + 256) % 256; };
  marks.forEach((m, k) => {
    m.onpointerdown = e => {
      e.preventDefault(); e.stopPropagation(); m.setPointerCapture(e.pointerId);
      m.onpointermove = ev => { q.vibe[k] = posAt(ev.clientX); paint(); send(); };
      m.onpointerup = () => { m.onpointermove = null; };
    };
  });
  ring.onpointermove = e => { if (e.target == ring) ring.title = vibeName(posAt(e.clientX)); };
  ring.onpointerdown = e => e.stopPropagation();  // not a new colour on the bar under it
  ring.ondblclick = () => { q.vibe = [0, 255]; paint(); send(); };
  ring.append(...offs, now, ...marks);
  paint();
  return ring;
}
// One round as it plays: as is, the colours as they are; a loop squeezes the stops into (n-1)/n
// and blends back to the first colour; there and back runs to the last colour at half way and back
function played(q) {
  const n = q.colors.length, s = q.stops && q.stops.length == n ? q.stops : evenStops(n), m = q.mids || [];
  if (q.mode == null || q.mode == 2) return {colors: q.colors, stops: s, mids: m};
  if (q.mode == 1) {
    const k = (n - 1) / n;  // evenly spaced that is n equal steps
    return {colors: q.colors.concat([q.colors[0]]), stops: s.map(v => v * k).concat([1]), mids: m.concat([0.5])};
  }
  const back = q.colors.slice(0, -1).reverse(), bs = s.slice(0, -1).reverse().map(v => 1 - v / 2);
  return {colors: q.colors.concat(back), stops: s.map(v => v / 2).concat(bs), mids: m.concat(m.slice().reverse().map(v => 1 - v))};
}
function paletteEditor(q, i) {
  const maxC = S.palMax || 7;
  if (!q.stops || q.stops.length != q.colors.length) q.stops = evenStops(q.colors.length);
  if (!q.mids || q.mids.length != q.colors.length - 1) q.mids = Array(q.colors.length - 1).fill(0.5);
  const box = h('div', {className: 'pal'});
  const sw = tip(h('div', {className: 'sw'}), H.palStops);
  const ring = vibeStrip(q, () => send1({vibe: q.vibe}));
  const pl = q.mode != null ? tip(h('div', {className: 'played'}), H.palPlayed) : null;
  const paint = () => {
    sw.style.background = palGrad(q);
    if (pl) pl.style.background = palGrad(played(q));
    // Every palette picker on the page (the preset's, beamLED's lock and sparkle colour) shows it as it is now
    document.querySelectorAll('.pdd').forEach(w => { if (w.refresh) w.refresh(); });
  };
  const send1 = o => throttle('pal' + i + Object.keys(o).join(), () => post('/api/palette', Object.assign({index: i}, o)));
  const sendCols = () => send1({colors: q.colors, stops: q.stops, mids: q.mids});
  // Line 1: name, the colours, delete
  const nm = tip(h('input', {type: 'text', value: q.name, maxLength: 15}), H.palName);
  nm.onchange = () => { q.name = nm.value; send1({name: q.name}); nm.blur(); draw(); };
  const del = button('✕', H.palDelete, {className: 'del'});
  del.setAttribute('aria-label', 'Delete palette ' + q.name);
  let armed = null;
  del.onclick = () => {
    if (armed) { clearTimeout(armed); post('/api/palettes', {delete: i}).then(useState); return; }
    del.textContent = 'Delete?'; del.className = 'del warn';
    armed = setTimeout(() => { armed = null; del.textContent = '✕'; del.className = 'del'; }, 3000);
  };
  if (S.palettes.length <= 1) off(del, 'the only palette.');
  box.append(h('div', {className: 'l1'}, nm, sw, del));
  // Line 2 (palettes that have them): how a round plays, that round, the vibe
  if (q.mode != null) {
    const l2 = h('div', {className: 'l2'});
    if (q.mode != null) {
      const mode = tip(h('select'), H.palMode);
      MODES_PAL.forEach(([l, hint], k) => mode.append(h('option', {value: k, textContent: l, title: hint, selected: q.mode == k})));
      const say = () => pl.dataset.tip = H.palPlayed + ' ' + MODES_PAL[q.mode][0] + ': ' + MODES_PAL[q.mode][1] + '.';
      mode.onchange = () => { q.mode = +mode.value; send1({mode: q.mode}); mode.blur(); paint(); say(); };
      say();
      l2.append(mode, pl);
    }
    box.append(l2);
  }
  // Click the bar to add a colour there, in the colour the palette already has at that point
  // (so nothing changes until it is picked)
  const colourAt = t => {
    let k = 0;
    while (k < q.stops.length - 1 && q.stops[k + 1] < t) k++;
    if (t <= q.stops[0]) return q.colors[0];
    if (k >= q.stops.length - 1) return q.colors[q.colors.length - 1];
    const a = hexRgb(q.colors[k]), b = hexRgb(q.colors[k + 1]), span = q.stops[k + 1] - q.stops[k];
    let f = span > 0 ? (t - q.stops[k]) / span : 0;
    const m = q.mids[k];
    if (m != null && Math.abs(m - 0.5) > 1e-3 && f > 0 && f < 1) f = Math.pow(f, Math.log(0.5) / Math.log(m));
    return '#' + a.map((v, n) => Math.round(v + (b[n] - v) * f).toString(16).padStart(2, '0')).join('');
  };
  sw.onpointerdown = e => {
    if (e.target != sw || q.colors.length >= maxC) return;
    const r = sw.getBoundingClientRect();
    const t = Math.round(Math.min(1, Math.max(0, (e.clientX - r.left) / r.width)) * 1000) / 1000;
    let j = 0;
    while (j < q.stops.length && q.stops[j] <= t) j++;
    const n0 = q.colors.length;
    q.colors.splice(j, 0, colourAt(t));
    q.stops.splice(j, 0, t);
    // the stretch it lands in splits in two, each blended straight
    if (j == 0) q.mids.unshift(0.5); else if (j >= n0) q.mids.push(0.5); else q.mids.splice(j - 1, 1, 0.5, 0.5);
    sendCols(); paint(); markers();
  };
  // A colour goes when its marker is dragged off the bar (or with Delete); at least 2 stay
  const remove = j => {
    if (q.colors.length <= 2) return;
    const n0 = q.colors.length;
    q.colors.splice(j, 1); q.stops.splice(j, 1);
    // its two stretches become one, blended straight
    if (j == 0) q.mids.shift(); else if (j == n0 - 1) q.mids.pop(); else q.mids.splice(j - 1, 2, 0.5);
    sendCols(); paint(); markers();
  };
  const midAt = j => (q.stops[j] + q.mids[j] * (q.stops[j + 1] - q.stops[j])) * 100 + '%';
  // The midpoint diamonds under the bar, one per stretch between two colours
  const midHandle = j => {
    const d = tip(h('div', {className: 'mid' + (Math.abs(q.mids[j] - 0.5) > 1e-3 ? ' set' : ''), tabIndex: 0, role: 'slider'}),
      H.palMid + ' (between colours ' + (j + 1) + ' and ' + (j + 2) + ': ' + q.mids[j].toFixed(2) + ')');
    d.setAttribute('aria-label', 'Midpoint between colours ' + (j + 1) + ' and ' + (j + 2));
    d.style.left = midAt(j);
    const set = m => {
      q.mids[j] = Math.round(Math.min(0.98, Math.max(0.02, m)) * 100) / 100;
      d.style.left = midAt(j); d.classList.toggle('set', Math.abs(q.mids[j] - 0.5) > 1e-3); paint(); sendCols();
    };
    d.ondblclick = () => set(0.5);
    d.onkeydown = e => {
      if (e.key == 'ArrowLeft' || e.key == 'ArrowRight') { e.preventDefault(); set(q.mids[j] + (e.key == 'ArrowRight' ? 0.02 : -0.02)); }
      else if (e.key == 'Home') { e.preventDefault(); set(0.5); }
    };
    d.onpointerdown = e => {
      e.preventDefault(); e.stopPropagation(); d.setPointerCapture(e.pointerId); d.classList.add('drag');
      d.onpointermove = ev => {
        const r = sw.getBoundingClientRect(), span = q.stops[j + 1] - q.stops[j];
        if (span > 0) set(((ev.clientX - r.left) / r.width - q.stops[j]) / span);
      };
      d.onpointerup = () => { d.onpointermove = null; d.classList.remove('drag'); };
    };
    return d;
  };
  // The colour markers on the bar: tap one for its colour picker, drag it along to move it
  // (kept between its neighbours; its two diamonds follow)
  const markers = () => {
    const mh = q.colors.slice(0, -1).map((c, j) => midHandle(j));
    const follow = k => { if (mh[k]) mh[k].style.left = midAt(k); };
    sw.replaceChildren(ring, ...mh, ...q.colors.map((c, j) => {
      const mk = tip(h('div', {className: 'stop', tabIndex: 0, role: 'button'}), H.palColour + ' (colour ' + (j + 1) + ' of ' + q.colors.length + ')');
      mk.setAttribute('aria-label', 'Colour ' + (j + 1) + ' of ' + q.colors.length);
      mk.style.left = (q.stops[j] * 100) + '%';
      mk.style.background = c;
      // The picker belongs to the marker; focused while open, so the page holds its redraws
      const ci = h('input', {type: 'color', value: c, tabIndex: -1});
      ci.oninput = () => { q.colors[j] = ci.value; mk.style.background = ci.value; paint(); sendCols(); };
      ci.onchange = () => ci.blur();
      mk.append(ci);
      const pick = () => { ci.focus({preventScroll: true}); try { if (ci.showPicker) ci.showPicker(); else ci.click(); } catch (e) { ci.click(); } };
      mk.onkeydown = e => {
        if (e.key == 'Enter' || e.key == ' ') { e.preventDefault(); pick(); }
        else if (e.key == 'Delete' || e.key == 'Backspace') { e.preventDefault(); remove(j); }
      };
      mk.onpointerdown = e => {
        if (e.target == ci) return;
        e.preventDefault(); mk.setPointerCapture(e.pointerId);
        const x0 = e.clientX, y0 = e.clientY;
        let moved = false, outside = false;
        mk.onpointermove = ev => {
          if (!moved && Math.abs(ev.clientX - x0) < 4 && Math.abs(ev.clientY - y0) < 4) return;  // a tap so far
          moved = true; mk.classList.add('drag');
          const r = sw.getBoundingClientRect();
          // Pulled well away from the bar: let go there to remove this colour
          outside = q.colors.length > 2 && (ev.clientY > r.bottom + 36 || ev.clientY < r.top - 36);
          mk.classList.toggle('off', outside);
          const lo = j > 0 ? q.stops[j - 1] : 0, hi = j < q.stops.length - 1 ? q.stops[j + 1] : 1;
          q.stops[j] = Math.round(Math.min(hi, Math.max(lo, (ev.clientX - r.left) / r.width)) * 1000) / 1000;
          mk.style.left = (q.stops[j] * 100) + '%'; follow(j - 1); follow(j); paint(); sendCols();
        };
        mk.onpointerup = () => {
          mk.onpointermove = null; mk.classList.remove('drag');
          if (outside) remove(j);
          else if (!moved) pick();
        };
      };
      return mk;
    }));
  };
  paint();
  markers();
  return box;
}
// The Palettes section: every palette, + Add palette, and (a box with BOX.factoryPalettes) the
// factory palettes the list lacks
function palettesSection() {
  const pc = h('div', {className: 'card'});
  S.palettes.forEach((q, i) => pc.append(paletteEditor(q, i)));
  const max = S.maxPalettes || 16, full = S.palettes.length >= max;
  const add = button('+ Add palette', H.palAddPalette + ' ' + S.palettes.length + ' of ' + max + ' used.', {className: 'pal-add'});
  add.onclick = () => post('/api/palettes', {add: S.palettes.length - 1}).then(useState);
  if (full) off(add, 'all ' + max + ' palettes used.');
  const btns = h('div', {className: 'btns'}, add);
  const missing = (BOX.factoryPalettes || []).filter(n => !S.palettes.some(q => q.name == n));
  if (missing.length) {
    const fb = button('Add factory palettes (' + missing.length + ')', H.palFactory, {className: 'pal-add'});
    fb.onclick = () => post('/api/palettes', {factory: true}).then(useState);
    if (full) off(fb, 'all ' + max + ' palettes used.');
    btns.append(fb);
  }
  pc.append(btns);
  return [heading('Palettes', H.palettes), pc];
}

// ==== Music in: the director's music block over sACN (a box with kick flash shows it too)
function musicCard() {
  const M = S.music || {enabled: false, universe: 100, address: 1};
  const set = o => { Object.assign(M, o); post('/api/music', o); draw(); };
  const flag = (label, key, help, on = !!M[key]) => {
    const b = button(on ? 'Enabled' : 'Disabled', help, {className: on ? 'on' : ''});
    b.onclick = () => set({[key]: !on});
    return tip(h('div', {className: 'row'}, h('label', {textContent: label}), b), help);
  };
  const testDrop = button('Test drop', H.musicTest), testStop = button('Test stop', H.musicTest);
  testDrop.onclick = () => post('/api/music', {test: 'drop'});
  testStop.onclick = () => post('/api/music', {test: 'stop'});
  const uni = h('input', {type: 'number', min: 1, max: 63999, step: 1, value: M.universe});
  uni.onchange = () => set({universe: Math.round(+uni.value)});
  const adr = h('input', {type: 'number', min: 1, max: 496, step: 1, value: M.address});
  adr.onchange = () => set({address: Math.round(+adr.value)});
  return h('div', {className: 'card'},
    flag('Music in', 'enabled', H.music),
    field('Universe', uni, H.musicUniverse),
    field('Address', adr, H.musicAddress),
    flag('Pick looks', 'pick', H.musicPick),
    flag(BOX.keepOn || 'Keep on', 'keepOn', H.musicKeepOn),
    slider('Accents', 0, 1, 0.05, M.accents != null ? M.accents : 0.4, v => Math.round(v * 100) + '%',
      v => { M.accents = v; throttle('ma', () => post('/api/music', {accents: v})); }, H.musicAccents),
    flag('Hits', 'hits', H.musicHits, M.hits !== false),
    ...(M.kickFlash != null ? [flag('Kick flash', 'kickFlash', H.musicKick)] : []),
    tip(h('div', {className: 'btns'}, testDrop, testStop), H.musicTest),
    slider('Follow the music', 0, 3, 0.05, M.depth != null ? M.depth : 1, v => Math.round(v * 100) + '%',
      v => { M.depth = v; throttle('md', () => post('/api/music', {depth: v})); }, H.musicDepth),
    h('div', {className: 'hint', id: 'music'}));
}

// ==== The settings file: everything in one file, downloaded or loaded (it replaces what the box
// has, then the box restarts). BOX.file: key (the file's mark), name (file name start),
// savedNote, loadHelp, summary(d) (what the file holds, or throws), restore(d, text) (sends it)
function backupCard() {
  const F = BOX.file;
  const msg = h('div', {className: 'hint'});
  const dl = button('Download settings file', H.backup);
  dl.onclick = async () => {
    try {
      const r = await fetch('/api/backup');
      if (!r.ok) throw new Error(await r.text());
      const text = await r.text();
      const day = new Date().toISOString().slice(0, 10);
      const a = h('a', {href: URL.createObjectURL(new Blob([text], {type: 'application/json'})), download: F.name() + '-settings-' + day + '.json'});
      document.body.append(a); a.click(); a.remove();
      setTimeout(() => URL.revokeObjectURL(a.href), 5000);
      msg.textContent = 'Saved.' + (F.savedNote ? ' ' + F.savedNote : '');
    } catch (e) { msg.textContent = 'Could not download: ' + e.message; }
  };
  const file = h('input', {type: 'file', accept: '.json,application/json', id: 'settingsFile'});
  const load = button('Load and restart', F.loadHelp);
  const noFile = 'no file chosen.';
  off(load, noFile);
  let data = null, text = null, armed = 0;
  file.onchange = async () => {
    data = null; load.textContent = 'Load and restart'; load.className = ''; off(load, noFile);
    const f = file.files && file.files[0];
    if (!f) { msg.textContent = ''; return; }
    try {
      const t = await f.text(), d = JSON.parse(t);
      if (d[F.key] != 1 || !Array.isArray(d.presets) || !Array.isArray(d.palettes)) throw new Error('not a ' + BOX.name + ' settings file');
      msg.textContent = F.summary(d);
      data = d; text = t; on(load);
    } catch (e) { msg.textContent = 'Can’t use this file: ' + e.message; off(load, 'unusable file.'); }
  };
  load.onclick = async () => {
    if (!data) return;
    if (Date.now() - armed > 3000) {  // first tap asks, a second within 3 s loads
      armed = Date.now(); load.textContent = 'Load now?'; load.className = 'warn';
      setTimeout(() => { if (Date.now() - armed >= 3000) { load.textContent = 'Load and restart'; load.className = ''; } }, 3100);
      return;
    }
    load.disabled = true; load.textContent = 'Loading…';
    try {
      await F.restore(data, text);
      msg.textContent = 'Loaded. The box restarts; this page reconnects by itself.';
    } catch (e) { msg.textContent = 'Not loaded: ' + e.message; load.disabled = false; load.textContent = 'Load and restart'; load.className = ''; }
  };
  return h('div', {className: 'card'},
    h('div', {className: 'btns'}, dl),
    h('div', {className: 'row'}, h('label', {textContent: 'Load a file', htmlFor: 'settingsFile'}), file),
    h('div', {className: 'btns'}, load), msg);
}

// ==== Status: what the box says about itself (rows [key, label], filled by showStatus), Restart
function statusSection(rows) {
  const stats = h('dl', {className: 'stats'});
  for (const [k, label] of rows) stats.append(h('dt', {textContent: label}), h('dd', {id: 'st-' + k}));
  const rs = button('Restart', H.restart);
  let rsArmed = 0;
  rs.onclick = () => {
    if (Date.now() - rsArmed > 3000) {  // first tap asks, a second within 3 s restarts
      rsArmed = Date.now(); rs.textContent = 'Restart now?'; rs.className = 'warn';
      setTimeout(() => { if (Date.now() - rsArmed >= 3000) { rs.textContent = 'Restart'; rs.className = ''; } }, 3100);
      return;
    }
    rs.disabled = true; rs.textContent = 'Restarting…';
    post('/api/restart', {}).catch(() => {});
  };
  return [heading('Status', H.status), h('div', {className: 'card'}, stats, h('div', {className: 'btns'}, rs))];
}
const stat = (k, t) => { const e = document.getElementById('st-' + k); if (e) e.textContent = t; };
// What both boxes show the same way: running time and why it started, memory, Auto's count, the
// music's line
function showShared() {
  if (S.uptime != null) {
    const u = S.uptime, d = Math.floor(u / 86400), hr = Math.floor(u / 3600) % 24, mi = Math.floor(u / 60) % 60;
    stat('up', (d ? d + ' d ' : '') + (d || hr ? hr + ' h ' : '') + mi + ' min · started by ' + (S.resetReason || '?'));
  }
  if (S.heap != null) stat('heap', Math.round(S.heap / 1024) + ' KB' + (S.heapMin != null ? ' (least ' + Math.round(S.heapMin / 1024) + ' KB)' : '') +
    (S.heapBlock != null ? ', largest block ' + Math.round(S.heapBlock / 1024) + ' KB' : ''));
  const mu = S.music || {};
  const al = document.getElementById('autoLeft');
  if (al) {
    const n = Math.ceil(S.autoLeft);
    al.textContent = mu.picking ? 'Music in picks the presets'
      : S.auto && S.auto.enabled && S.autoLeft >= 0 ? 'next in ' + (S.auto.inBars ? n + ' bar' + (n == 1 ? '' : 's') : n + ' s') : '';
  }
  const mt = document.getElementById('music');
  if (mt) mt.textContent = mu.text || '';
  const v = mu.vibe != null && mu.vibe >= 0 ? mu.vibe : -1;  // the director's vibe on the palettes' strips
  document.querySelectorAll('.pal .ring .now').forEach(n => { n.style.display = v < 0 ? 'none' : 'block'; n.style.left = (v + 0.5) / 2.56 + '%'; });
}

// ==== Redrawing without disturbing the hand: the board pushes its status once a second; a change
// counter (rev) for what that doesn't carry (names, the preset list): the page reloads.
let held = false, redrawDue = false, reloadDue = false;
// While a slider is dragged or a text field has the cursor, redraws wait
addEventListener('pointerdown', () => { held = true; }, true);
addEventListener('pointerup', () => { held = false; setTimeout(settle, 0); }, true);
addEventListener('focusout', () => setTimeout(settle, 0), true);
let openMenu = null;  // a gradient list (gradSelect) that is open
const editing = () => held || (openMenu && openMenu.isConnected) || (document.activeElement && /^(INPUT|SELECT|TEXTAREA)$/.test(document.activeElement.tagName) &&
  document.activeElement.type != 'range' && document.activeElement.type != 'checkbox');
function settle() {
  if (editing()) return;
  if (reloadDue) { reloadDue = false; redrawDue = false; load(); }
  else if (redrawDue) { redrawDue = false; drawKept(); }
}
const redraw = () => { redrawDue = true; settle(); };
function moveSlider(key, v) {
  const s = sliders[key];
  if (!s) return redraw();
  if (held && document.activeElement == s.r) return;  // being dragged here
  s.r.value = s.pos(v * s.k); s.o.textContent = s.fmt(v * s.k);  // v as kept; shown in the slider's unit and scale
}
const reload = () => { reloadDue = true; settle(); };

// One page at a time. This page's id lasts as long as the page, so reconnecting (after a board
// restart, say) isn't "another page". When another page has the box, this one asks before taking
// over; a page that loses it to another shows the same question and lets go of its connection.
const pageId = Math.random().toString(36).slice(2, 12) + Date.now().toString(36);
let sock = null, away = false;
function elsewhere(text) {
  away = true;
  hideTip();
  document.getElementById('elsewhere-text').textContent = text;
  document.getElementById('elsewhere').style.display = 'flex';
}
if (document.getElementById('elsewhere-go')) document.getElementById('elsewhere-go').onclick = () => {
  document.getElementById('elsewhere').style.display = 'none';
  away = false;
  load().then(() => live(true));
};

// The live connection (BOX.wsPath): one page at a time (PAGE, BUSY, TAKEN) and the box's status once a
// second (STATUS). Binary frames are the box's own (BOX.onBinary: beamLED's OSC and preview)
function live(take = false) {
  const ws = sock = new WebSocket('ws://' + location.host + (BOX.wsPath || '/'));
  ws.binaryType = 'arraybuffer';
  ws.onopen = () => ws.send(JSON.stringify({COMMAND: 'PAGE', ID: pageId, TAKE: take}));
  ws.onmessage = e => {
    if (typeof e.data != 'string') { if (BOX.onBinary) BOX.onBinary(e.data); return; }
    const m = JSON.parse(e.data);
    if (m.COMMAND == 'BUSY') {
      elsewhere(BOX.name + ' is open in another window or on another device. Continue to use it here?');
      ws.close();
    } else if (m.COMMAND == 'TAKEN') {
      elsewhere(BOX.name + ' is now open in another window or on another device. Continue to use it here?');
      ws.close();
    } else if (m.COMMAND == 'STATUS') {
      if (!ws.accepted) { ws.accepted = true; if (BOX.onAccepted) BOX.onAccepted(ws); }
      const st = m.DATA;
      if (!S) return;
      // Something the page shows changed on the box (not by this page: its own changes come back
      // with their rev): fetch the state again
      if (!(S.rev >= st.rev) || st.presetCount != S.presets.length) { S.rev = st.rev; reload(); }
      let changed = st.current != S.current || st.on != S.on;
      // Unsaved edits per preset (one bit each): the • marks and the Save button follow
      S.presets.forEach((q, i) => { const c = !!(st.changed >>> i & 1); if (q.changed != c) { q.changed = c; changed = true; } });
      motionClock = {t: performance.now(), m: st.motion || []};
      { const now = performance.now(); mapClock = {t: now, dt: Math.min(2000, Math.max(200, now - mapClock.t)), tr: (st.music || {}).trace || [], lv: (st.music || {}).levelTrace}; }
      Object.assign(S, st);
      if (changed) redraw(); else showStatus();
      {  // the brightness's map: drawn once the status brings it
        const lr = BOX.levelSlider && BOX.levelSlider.row();
        if (lr && lr.isConnected && !lr.querySelector('select.mus')) levelMarks(lr, BOX.levelSlider);
      }
    } else if (m.COMMAND == 'PATH_ADDED' || m.COMMAND == 'PATH_REMOVED') {
      reload();
    }
  };
  // The board restarted or the network dropped: connect again (and reload, things may differ).
  // Not when another page has it: this one waits for "Continue here".
  ws.onclose = () => {
    if (away || ws != sock) return;
    setTimeout(() => { if (away) return; reloadDue = true; settle(); live(); }, 3000);
  };
}
