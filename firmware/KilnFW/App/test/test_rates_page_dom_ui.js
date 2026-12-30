/* Node-only fake-DOM test of rates_page.html's real page script (docs/ENERGY_RATES.md package r2): load, form <-> JSON round trip, read-only mode and its
 * flicker, the three 409 cases of the save flow (unreadable file with and without a .bad copy, restore in progress), the discard button, the size of the
 * worst-case POST, focus handling and accessible names of the period rows. The page script is executed VERBATIM against a small fake DOM and a fake fetch.
 * Run: node firmware/KilnFW/App/test/test_rates_page_dom_ui.js     Exit 0 on all-pass, 1 otherwise. */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const read = (f) => fs.readFileSync(resolveDriverFile(DIR, f), 'utf8');

let passed = 0, failed = 0;
function assert(cond, label) { if (cond) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); } }
const eq = (a, b, label) => assert(JSON.stringify(a) === JSON.stringify(b), label + ' (got ' + JSON.stringify(a) + ')');

// ---- fake DOM ----
function makeDoc() {
  const doc = { activeElement: null, byId: {} };
  class El {
    constructor(tag) { this.tag = tag; this.children = []; this.parent = null; this.attrs = {}; this.handlers = {}; this.value = ''; this.checked = false;
      this.disabled = false; this.hidden = false; this.textContent = ''; this.className = ''; this.id = ''; }
    get nextSibling() { if (!this.parent) return null; const i = this.parent.children.indexOf(this); return this.parent.children[i + 1] || null; }
    appendChild(c) { if (c.parent) c.parent.children.splice(c.parent.children.indexOf(c), 1); c.parent = this; this.children.push(c); return c; }
    insertBefore(c, ref) {
      if (c.parent) c.parent.children.splice(c.parent.children.indexOf(c), 1);
      c.parent = this;
      const i = ref ? this.children.indexOf(ref) : -1;
      if (i < 0) this.children.push(c); else this.children.splice(i, 0, c);
      return c;
    }
    remove() { if (this.parent) { this.parent.children.splice(this.parent.children.indexOf(this), 1); this.parent = null; } }
    addEventListener(ev, fn) { (this.handlers[ev] = this.handlers[ev] || []).push(fn); }
    setAttribute(k, v) { this.attrs[k] = String(v); }
    getAttribute(k) { return Object.prototype.hasOwnProperty.call(this.attrs, k) ? this.attrs[k] : null; }
    focus() { if (!this.disabled && !this.hidden) doc.activeElement = this; }
    select() {}
    fire(ev) { return Promise.all((this.handlers[ev] || []).map((f) => f({ target: this, preventDefault() {} }))); }
    click() { return this.fire('click'); }
  }
  doc.El = El;
  doc.createElement = (t) => new El(t);
  doc.createTextNode = (t) => { const e = new El('#text'); e.textContent = t; return e; };
  doc.getElementById = (id) => doc.byId[id] || null;
  return doc;
}
const flush = async (n) => { for (let i = 0; i < (n || 40); i++) await new Promise((r) => setImmediate(r)); };
const resp = (status, text) => ({ ok: status >= 200 && status < 300, status, text: () => Promise.resolve(text), json: () => Promise.resolve(JSON.parse(text)) });

const html = read('rates_page.html');
const script = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map((m) => m[1]).find((t) => t.includes('RATES_FORM_BEGIN'));
const appjs = read('app.js');
const winPre = {};
new Function('window', appjs.match(/KCDUR_BEGIN([\s\S]*?)KCDUR_END/)[1])(winPre);
new Function('window', appjs.match(/KCRATE_BEGIN([\s\S]*?)KCRATE_END/)[1])(winPre);

const SCHED = { v: 1, currency: '$', note: 'Plan', default_price: 4000, max_entries: 24, price_unit: 0.0001, entries: [
  { months: 4095, days: 127, start_min: 960, end_min: 1260, price: 6150 },
  { months: 992, days: 31, start_min: 0, end_min: 360, price: 2000 },
  { months: 4095, days: 96, start_min: 0, end_min: 1440, price: 3000 }] };

async function boot(opts) {
  opts = opts || {};
  const doc = makeDoc();
  for (const m of html.matchAll(/<(input|button|textarea|div|p|span)\b[^>]*\bid="([^"]+)"/g)) doc.byId[m[2]] = new doc.El(m[1]);
  const g = (id) => doc.byId[id];
  const calls = [];
  const winHandlers = {};
  const routes = Object.assign({ 'GET /api/rates': () => resp(200, JSON.stringify(opts.schedule || SCHED)) }, opts.routes || {});
  const sb = {
    console: { log() {}, warn() {}, error() {} }, Promise, JSON, Math, Number, Array, Object, String, Date,
    document: doc, navigator: {}, setInterval() { return 1; }, clearInterval() {},
    fetch: (url, init) => {
      const key = ((init && init.method) || 'GET') + ' ' + url;
      calls.push({ key, body: init && init.body });
      const h = routes[key];
      return Promise.resolve(h ? h(init) : resp(404, 'no route ' + key));
    },
    kcConfirm: (msg) => { calls.push({ key: 'confirm', msg }); return Promise.resolve(opts.confirm !== false); },
    kcIsAuthCancelled: () => false,
    kcClock12: winPre.kcClock12, kcRatePriceAt: winPre.kcRatePriceAt,
    kcSessionRole: opts.role,
    addEventListener(ev, fn) { (winHandlers[ev] = winHandlers[ev] || []).push(fn); },
  };
  sb.window = sb;
  vm.createContext(sb);
  vm.runInContext(script, sb);
  await flush();
  const rows = () => g('rtRows').children;
  const setRole = (r) => { sb.kcSessionRole = r; (winHandlers[r === 'admin' ? 'kc-admin-role' : 'kc-logout'] || []).forEach((f) => f()); };
  return { g, sb, calls, rows, setRole, doc };
}
const btnOf = (row, label) => { const out = []; (function walk(e) { if (e.tag === 'button' && e.textContent === label) out.push(e); e.children.forEach(walk); })(row); return out[0]; };
const fieldOf = (row, tag, pred) => { const out = []; (function walk(e) { if (e.tag === tag && pred(e)) out.push(e); e.children.forEach(walk); })(row); return out; };

(async () => {
  // ---- load, role flicker, read-only ----
  let p = await boot({ role: undefined });
  eq(p.rows().length, 3, 'the three stored periods are shown');
  assert(p.g('rtLoggedOut').hidden === true, 'before the session answers no "log in" notice flashes');
  assert(p.g('rtSave').disabled && p.g('rtAdd').disabled && p.g('rtCur').disabled, 'and nothing is editable yet');
  p.setRole('none');
  assert(p.g('rtLoggedOut').hidden === false, 'a logged-out viewer is told to log in');
  assert(p.rows().every((r) => fieldOf(r, 'input', () => true).every((i) => i.disabled) && btnOf(r, 'Remove').disabled), 'read-only: every period control is disabled');
  assert(p.g('rtSave').disabled && p.g('rtLoad').disabled && p.g('rtAdd').disabled, 'read-only: Save, Load and Add are disabled');
  p.setRole('admin');
  assert(p.g('rtLoggedOut').hidden === true && !p.g('rtSave').disabled && !p.g('rtAdd').disabled, 'admin: editable, notice hidden');
  assert(/\$0\.\d+ per kWh/.test(p.g('rtNow').textContent), 'the what-applies-now line is filled: ' + p.g('rtNow').textContent);

  // ---- readForm/fillForm round trip through the JSON box ----
  p = await boot({ role: 'admin' });
  await p.g('rtCopy').click();
  const out = JSON.parse(p.g('rtJson').value);
  eq(out, { v: 1, currency: '$', note: 'Plan', default_price: 4000, entries: SCHED.entries }, 'form -> JSON equals the stored schedule');
  const many = { v: 1, currency: '€', note: 'n', default_price: 0, entries: [] };
  for (let i = 0; i < 24; i++) many.entries.push({ months: 1 + i, days: 1 + (i % 127), start_min: i * 10, end_min: i * 10 + 5, price: 100 + i });
  p.g('rtJson').value = JSON.stringify(many);
  await p.g('rtLoad').click();
  eq(p.rows().length, 24, '24 pasted periods fill 24 rows');
  assert(p.g('rtAdd').disabled, 'at the maximum the Add button is disabled');
  p.g('rtJson').value = '';
  await p.g('rtCopy').click();
  eq(JSON.parse(p.g('rtJson').value).entries, many.entries, '24 rows: form -> JSON gives the same periods back');
  p.g('rtJson').value = '{"entries":[{"months":"4095"}]}';
  await p.g('rtLoad').click();
  assert(/Period 1/.test(p.g('rtJsonStatus').textContent) && p.rows().length === 24, 'a bad paste is refused with the period named and leaves the form alone');

  // ---- worst-case POST size ----
  const worst = { v: 1, currency: '€€€', note: '€'.repeat(40), default_price: 60000, entries: [] };
  for (let i = 0; i < 24; i++) worst.entries.push({ months: 4095, days: 127, start_min: 1439, end_min: 1440, price: 60000 });
  let posted = null;
  p = await boot({ role: 'admin', schedule: worst, routes: { 'POST /api/rates': (init) => { posted = init.body; return resp(200, '{"ok":true}'); } } });
  await p.g('rtSave').click(); await flush();
  eq(posted && posted.length, 1305, 'the worst-case schedule posts exactly 1305 bytes');
  eq(p.g('rtStatus').textContent, 'Saved.', 'and is reported saved');

  // ---- the three 409 cases ----
  const unreadable = '{"ok":false,"error":"store_unreadable_at_boot","reason":"a stored setting ... cfg format ... ERASES ALL"}';
  p = await boot({ role: 'admin', routes: {
    'POST /api/rates': () => resp(409, unreadable),
    'GET /api/cfgfs': () => resp(200, JSON.stringify({ degraded: ['energy_rates.dat'], files: [{ name: 'energy_rates.dat' }, { name: 'energy_rates.dat.bad' }] })),
    'POST /api/cfgfs/discard_rejected?store=energy_rates.dat': () => resp(200, 'ok'),
  } });
  await p.g('rtSave').click(); await flush();
  assert(/could not be read at startup/.test(p.g('rtStatus').textContent) && !/ERASES|cfg format/.test(p.g('rtStatus').textContent), 'rejected file: the page text, never the device reason');
  assert(p.g('rtRecover').hidden === false && p.g('rtDiscard').hidden === false, 'rejected file: the discard button is offered to the admin');
  assert(!/Restart the controller/.test(p.g('rtRecoverText').textContent), 'rejected file: no restart advice');
  const before = p.calls.length;
  await p.g('rtDiscard').click(); await flush();
  const after = p.calls.slice(before).map((c) => c.key);
  eq(after, ['confirm', 'POST /api/cfgfs/discard_rejected?store=energy_rates.dat', 'GET /api/rates'], 'discard: confirm, POST the discard, reload the schedule');
  eq(p.calls.slice(before)[0].msg, 'Your saved rate schedule will be deleted. A copy of the damaged file is kept.', 'discard: the confirmation text');
  assert(p.g('rtRecover').hidden === true, 'discard: the recovery box goes away');

  p = await boot({ role: 'admin', confirm: false, routes: {
    'POST /api/rates': () => resp(409, unreadable),
    'GET /api/cfgfs': () => resp(200, JSON.stringify({ degraded: ['energy_rates.dat'], files: [{ name: 'energy_rates.dat.bad' }] })),
  } });
  await p.g('rtSave').click(); await flush();
  const n0 = p.calls.length;
  await p.g('rtDiscard').click(); await flush();
  eq(p.calls.slice(n0).map((c) => c.key), ['confirm'], 'declining the confirmation sends nothing');

  p = await boot({ role: 'admin', routes: {
    'POST /api/rates': () => resp(409, unreadable),
    'GET /api/cfgfs': () => resp(200, JSON.stringify({ degraded: ['energy_rates.dat'], files: [{ name: 'energy_rates.dat' }] })),
  } });
  await p.g('rtSave').click(); await flush();
  assert(p.g('rtDiscard').hidden === true, 'no .bad copy (out of memory at boot): the discard button stays hidden');
  eq(p.g('rtRecoverText').textContent, 'Restart the controller when no firing is running.', 'and the restart advice is shown');

  p = await boot({ role: 'admin', routes: { 'POST /api/rates': () => resp(409, 'A backup restore is in progress. Try again when it has finished.') } });
  await p.g('rtSave').click(); await flush();
  eq(p.g('rtStatus').textContent, 'Not saved: A backup restore is in progress. Try again when it has finished.', 'restore in progress: its own plain text');
  assert(p.g('rtRecover').hidden === true && !p.calls.some((c) => c.key === 'GET /api/cfgfs'), 'restore in progress: no recovery box, no cfgfs read');

  p = await boot({ role: 'admin', routes: { 'POST /api/rates': () => resp(400, 'entries[1].end_min must be 1 to 1440 and greater than start_min') } });
  await p.g('rtSave').click(); await flush();
  assert(/Period 2\.end_min/.test(p.g('rtStatus').textContent), 'a device 400 reads Period N+1');

  // ---- names, order, focus ----
  p = await boot({ role: 'admin' });
  const r1 = p.rows()[0], r2 = p.rows()[1], r3 = p.rows()[2];
  eq(btnOf(r2, 'Move up').getAttribute('aria-label'), 'Move period 2 up', 'row buttons carry the period number');
  assert(btnOf(r1, 'Move up').disabled && btnOf(r3, 'Move down').disabled && !btnOf(r2, 'Move up').disabled, 'Move up/down are disabled at the ends');
  const down2 = btnOf(r2, 'Move down');
  await down2.click();
  assert(p.rows()[2] === r2 && p.rows()[1] === r3, 'Move down swaps the two rows (one insertBefore)');
  eq(btnOf(r2, 'Move up').getAttribute('aria-label'), 'Move period 3 up', 'the names follow the moved row');
  eq(btnOf(r3, 'Remove').getAttribute('aria-label'), 'Remove period 2', 'and the row it passed');
  assert(p.doc.activeElement === btnOf(r2, 'Move up'), 'focus moves to the still-enabled button of the moved row (its Move down is now disabled)');
  await btnOf(r3, 'Move up').click();
  assert(p.doc.activeElement === btnOf(r3, 'Move up') || btnOf(r3, 'Move up').disabled && p.doc.activeElement === btnOf(r3, 'Move down'), 'focus stays on the same row control');
  await btnOf(p.rows()[1], 'Remove').click();
  assert(p.rows().length === 2 && p.doc.activeElement === btnOf(p.rows()[1], 'Remove'), 'removing a row focuses the neighbour that took its place');
  await btnOf(p.rows()[1], 'Remove').click();
  await btnOf(p.rows()[0], 'Remove').click();
  assert(p.rows().length === 0 && p.doc.activeElement === p.g('rtAdd'), 'removing the last row focuses Add');

  // ---- add: focus, no early error ----
  await p.g('rtAdd').click();
  assert(p.rows().length === 1 && p.doc.activeElement === fieldOf(p.rows()[0], 'input', (i) => i.type === 'checkbox')[0], 'Add focuses the new period\'s first control');
  assert(p.g('rtErr').hidden === true, 'a new empty period shows no red error yet');
  await p.g('rtSave').click();
  assert(p.g('rtErr').hidden === false && /Period 1/.test(p.g('rtErr').textContent), 'pressing Save shows it');
  const priceIn = fieldOf(p.rows()[0], 'input', (i) => i.type === 'text')[0];
  const lbl = fieldOf(p.rows()[0], 'label', (l) => l.textContent === 'Price per kWh')[0];
  assert(lbl && lbl.htmlFor && lbl.htmlFor === priceIn.id, 'each field label is tied to its input by for/id');
  assert(fieldOf(p.rows()[0], 'fieldset', () => true).length === 2 && fieldOf(p.rows()[0], 'legend', (l) => l.textContent === 'Months').length === 1, 'months and days are fieldsets with legends');

  console.log(`\n${passed} passed, ${failed} failed`);
  process.exit(failed ? 1 : 0);
})().catch((e) => { console.log('FAIL: exception ' + (e && e.stack || e)); process.exit(1); });
