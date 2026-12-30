/* Node test: app.js pollSetupOffer() shows the "Setup is not finished" banner
 * only for SETUP not_done items; runtime-class items (class === 'runtime')
 * never trigger it (owner 2026-12-18). Missing class = setup (fail-closed).
 * Run: node firmware/KilnFW/App/test/test_setup_banner.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const LINES = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'app.js'), 'utf8').split('\n');
const raw = (l) => l.replace(/\r$/, '');
const s = LINES.findIndex((l) => raw(l) === '  var SETUP_OFFER_POLL_MS = 20000;');
const e = LINES.findIndex((l, i) => i >= s && raw(l) === '  window.setSetupBanner = setSetupBanner;');
if (s < 0 || e < 0) throw new Error('setup banner source range not found');
const SRC = LINES.slice(s, e + 1).join('\n');

let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function makeEl() {
  const a = {};
  return { children: [], parentNode: null, setAttribute: (k, v) => { a[k] = v; }, removeAttribute: (k) => { delete a[k]; },
    hasAttribute: (k) => k in a, addEventListener() {}, 
    insertBefore(c) { c.parentNode = this; this.children.push(c); }, appendChild(c) { c.parentNode = this; this.children.push(c); } };
}
async function run(items) {
  const body = makeEl(); const topbar = makeEl(); topbar.parentNode = body;
  const ctx = {
    document: { visibilityState: 'visible', body, createElement: makeEl, querySelector: () => topbar, getElementById: () => null },
    window: { location: { pathname: '/' } }, recoveryBannerEl: null, bannerEl: null, console,
    fetch: () => Promise.resolve({ ok: true, json: () => Promise.resolve({ items }) }),
  };
  ctx.window.location.pathname = '/';
  vm.createContext(ctx);
  vm.runInContext(SRC + '\nsetupBannerEl = buildSetupBanner(); pollSetupOffer();', ctx);
  await new Promise((r) => setImmediate(r));
  return vm.runInContext('setupBannerEl.hasAttribute("hidden")', ctx);
}
(async () => {
  assert(await run([{ key: 'safety_trip', status: 'not_done', class: 'runtime' }]) === true, 'runtime-only not_done: no banner');
  assert(await run([{ key: 'network', status: 'not_done', class: 'setup' }]) === false, 'setup not_done: banner shown');
  assert(await run([{ key: 'network', status: 'not_done' }]) === false, 'missing class treated as setup: banner shown');
  assert(await run([{ key: 'network', status: 'ok' }]) === true, 'all ok: no banner');
  console.log(passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();
