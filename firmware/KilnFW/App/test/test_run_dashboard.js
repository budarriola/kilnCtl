/* A heating run started off the dashboard continues there (zones_page.html start calls -> kcRunStarted in app.js),
 * and main_page.html's run card shows status, Abort and the Accept / Discard of an autotune result.
 * Run: node firmware/KilnFW/App/test/test_run_dashboard.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const MAIN = fs.readFileSync(resolveDriverFile(DIR, 'main_page.html'), 'utf8');
const APP = fs.readFileSync(resolveDriverFile(DIR, 'app.js'), 'utf8');
const ZONES = fs.readFileSync(resolveDriverFile(DIR, 'zones_page.html'), 'utf8');
const WIZ = fs.readFileSync(resolveDriverFile(DIR, 'setup_wizard_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function extractFunction(source, name) {
  const lines = source.split('\n'); const raw = (l) => l.replace(/\r$/, '');
  const a = lines.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = -1; for (let i = a + 1; i < lines.length; i++) if (raw(lines[i]) === '}') { b = i; break; }
  return lines.slice(a, b + 1).join('\n');
}
// ---- app.js kcRunStarted
const store = {};
const win = { sessionStorage: { setItem: (k, v) => { store[k] = v; }, getItem: (k) => (k in store ? store[k] : null), removeItem: (k) => { delete store[k]; } } };
{
  const s = APP.indexOf('window.kcRunStarted = function'); const e = APP.indexOf('\n  };', s) + 5;
  vm.runInContext(APP.slice(s, e), vm.createContext({ window: win }));
}
let navs = 0;
win.kcRunStarted('long run', () => { navs++; });
assert(navs === 1 && store.kcRunNotice === 'long run', 'start success navigates and carries the warning');
delete store.kcRunNotice;
win.kcRunStarted('', () => { navs++; });
assert(navs === 2 && !('kcRunNotice' in store), 'no warning stores nothing');
// ---- zones page wiring: navigation only on success
assert((ZONES.match(/kcRunStarted\(/g) || []).length === 3, 'zones page: three start sites call kcRunStarted');
assert(/if \(data\.ok\) window\.kcRunStarted\(/.test(ZONES), 'sweep start navigates only when ok (refusal stays)');
assert(/if \(r\.ok\) \{ azStartWarn = azStartWarning\(t\); window\.kcRunStarted/.test(ZONES), 'all-zones start navigates only on HTTP ok');
assert(/if \(j && j\.ok\) \{ window\.kcRunStarted\(/.test(ZONES), 'single-zone start navigates only when ok');
assert(WIZ.indexOf('kcRunStarted') < 0, 'setup wizard keeps its in-page sweep flow');
// ---- dashboard run card
const els = {};
['runCard', 'runCardNotice', 'runCardText', 'runCardMsg', 'runAbortBtn', 'runAcceptBtn', 'runDiscardBtn', 'runZonesLink'].forEach((id) => {
  els[id] = { hidden: true, textContent: '', disabled: false, attrs: {}, setAttribute(k, v) { this.attrs[k] = v; }, getAttribute(k) { return this.attrs[k]; } };
});
const calls = [];
let answers = [];
const wdw = { kcSessionRole: 'admin', sessionStorage: win.sessionStorage };
const ctx = { window: wdw, JSON, Number, Math, Promise, console,
  document: { getElementById: (id) => els[id] },
  fetch: (url, o) => { calls.push({ url, method: o && o.method, body: o && o.body }); const a = answers.length ? answers.shift() : { ok: true, text: '{}' };
    return Promise.resolve({ ok: a.ok, status: a.ok ? 200 : 409, text: () => Promise.resolve(a.text), json: () => Promise.resolve(JSON.parse(a.text)) }); } };
vm.createContext(ctx);
vm.runInContext('var runCardSawActive = false, runCardBusy = false, runCardMsgText = "", runCardLast = { at: null, sw: null };', ctx);
['runCardModel', 'runCardRender', 'runCardPost', 'runCardAccept', 'runCardDiscard', 'runCardAbort', 'pollRunCard'].forEach((n) => vm.runInContext(extractFunction(MAIN, n), ctx));
const run = (code) => vm.runInContext(code, ctx);
// ---- zone tile colour == graph line colour (one source: CH_COLORS / chColor)
{
  const c2 = vm.createContext({});
  vm.runInContext(MAIN.split('\n').find((l) => l.indexOf('const CH_COLORS') === 0).replace('const', 'var'), c2);
  ['chColor', 'zoneTileColor'].forEach((n) => vm.runInContext(extractFunction(MAIN, n), c2));
  let ok = true;
  for (let zi = 0; zi < 4; zi++) { if (vm.runInContext('zoneTileColor(' + zi + ',' + (zi + 2) + ')', c2) !== vm.runInContext('chColor(' + zi + ')', c2)) ok = false; }
  assert(ok, 'zone tile colour equals the graph line colour for each zone (incl. the safety TC tile, zone index)');
  assert(vm.runInContext('zoneTileColor(null, 2)', c2) === vm.runInContext('chColor(2)', c2), 'a channel with no zone uses its channel colour');
  assert((MAIN.match(/ctx\.strokeStyle = chColor\(zi\)/g) || []).length >= 2, 'both firing charts draw zone lines with chColor(zone index)');
  assert(!/background:' \+ chColor\(/.test(MAIN) && (MAIN.match(/zoneTileColor\(/g) || []).length >= 5, 'tiles take their colour only through zoneTileColor');
}
(async () => {
  let m = run('runCardModel({state:"stepping",zone:1,elapsed_s:40},{state:"idle"},false)');
  assert(m.show && m.abort === '/api/autotune/abort' && /zone 2/.test(m.text) && /40 s/.test(m.text), 'single-zone run: status text and abort route');
  m = run('runCardModel({state:"settling",method:"allzones",az_phase_name:"heat",est_remaining_s:600},null,false)');
  assert(m.show && /heat/.test(m.text) && /10 min/.test(m.text), 'all-zones run: phase and remaining shown');
  m = run('runCardModel({state:"idle"},{state:"running",zone_index:0,zones_done:0,zones_total:3},false)');
  assert(m.show && m.abort === '/api/zones/current_sweep/abort' && /zone 1/.test(m.text), 'current sweep: status and its abort route');
  m = run('runCardModel({state:"done",method:"allzones"},{state:"idle"},false)');
  assert(m.accept && m.discard && /not saved/.test(m.text), 'finished autotune offers Accept and Discard');
  m = run('runCardModel({state:"idle"},{state:"done",reason:"ok"},true)');
  assert(m.show && !m.accept && /saved/.test(m.text), 'finished sweep says saved, no Accept');
  m = run('runCardModel({state:"idle"},{state:"done"},false)');
  assert(!m.show, 'old sweep result is not shown on a fresh load');
  m = run('runCardModel({state:"idle"},{state:"idle"},true)');
  assert(!m.show, 'idle shows nothing');
  // warning carried over, shown once
  win.sessionStorage.setItem('kcRunNotice', 'about 15 h of 16 h');
  run('runCardRender({state:"stepping",zone:0},null)');
  assert(!els.runCardNotice.hidden && /15 h/.test(els.runCardNotice.textContent), 'start warning shown on dashboard');
  assert(win.sessionStorage.getItem('kcRunNotice') === null, 'warning consumed (shown once)');
  // Accept / Discard routes
  run('runCardLast = { at: {state:"done",method:"allzones"}, sw: null }');
  await run('runCardAccept()');
  assert(calls[0].url === '/api/autotune/accept' && calls[0].method === 'POST', 'Accept posts /api/autotune/accept');
  assert(/^Accepted/.test(run('runCardMsgText')), 'Accept success message');
  await run('runCardDiscard()');
  assert(calls.some((c) => c.url === '/api/autotune/abort' && c.method === 'POST'), 'Discard posts /api/autotune/abort');
  answers = [{ ok: false, text: '{"error":"not acceptable"}' }];
  await run('runCardAccept()');
  assert(/Accept failed: not acceptable/.test(run('runCardMsgText')), 'Accept refusal shown');
  run('runCardLast = { at: {state:"stepping"}, sw: null }; runCardRender({state:"stepping"}, null)');
  calls.length = 0;
  await run('runCardAbort()');
  assert(calls[0].url === '/api/autotune/abort', 'Abort posts the abort route');
  console.log(`${passed} passed, ${failed} failed`);
  process.exit(failed ? 1 : 0);
})();
