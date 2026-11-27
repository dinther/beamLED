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
  tipFor = el; tipBox.textContent = el.dataset.tip; tipBox.style.display = 'block';
  const app = document.getElementById('app'), m = app.getBoundingClientRect(), cs = getComputedStyle(app);
  const left = Math.max(0, m.left + parseFloat(cs.paddingLeft)), right = Math.min(innerWidth, m.right - parseFloat(cs.paddingRight));
  tipBox.style.left = left + 'px';
  tipBox.style.width = Math.max(0, right - left) + 'px';
}
function hideTip() { tipFor = null; tipBox.style.display = 'none'; }
addEventListener('pointerdown', e => { touch = e.pointerType != 'mouse'; }, true);
document.addEventListener('mouseover', e => {
  if (touch) return;
  const t = e.target.closest('[data-tip]');
  if (!t) hideTip(); else if (t != tipFor) showTip(t);
});
document.addEventListener('click', e => {
  const t = e.target.closest('[data-tip]');
  if (touch && t && e.target.tagName == 'LABEL') showTip(t);  // headings fold; their help: long press
  else if (touch) hideTip();
}, true);
document.addEventListener('contextmenu', e => {
  const t = e.target.closest('[data-tip]');
  if (t && touch) { e.preventDefault(); showTip(t); }
});
addEventListener('scroll', () => { if (!touch) hideTip(); }, true);
