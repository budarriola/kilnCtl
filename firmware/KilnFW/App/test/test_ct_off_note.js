/* Node-only test for L6 (NOTICES): the dashboard line "current sensors are switched off in the setup, although a zone was calibrated with one" (main_page.html, fed by
 * /api/dashboard_public "ct_off_cal"), and L2: the autotune cards pass the warm-up-hold flag to kcLeftText so they say "maybe sooner". Run: node firmware/KilnFW/App/test/test_ct_off_note.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const dir = resolveDriversDir(__dirname);
const SRC = fs.readFileSync(resolveDriverFile(dir, 'main_page.html'), 'utf8').replace(/\r/g, '');
const ZSRC = fs.readFileSync(resolveDriverFile(dir, 'zones_page.html'), 'utf8').replace(/\r/g, '');
let failed = 0;
function check(c, l) { console.log((c ? 'PASS: ' : 'FAIL: ') + l); if (!c) failed++; }
check(/<p id="ctOffNote" class="warn" hidden>Current sensors are switched off in the setup, although a zone was calibrated with one\./.test(SRC), 'the line exists, hidden by default, plain words');
const s = SRC.indexOf('function refreshCtOffNote()'), e = SRC.indexOf('/* Deferred: app.js');
check(s > 0 && e > s, 'refreshCtOffNote found');
const el = { hidden: true };
let body = null;
const ctx = { document: { getElementById: (id) => (id === 'ctOffNote' ? el : null) }, fetch: (u) => { ctx.url = u; return Promise.resolve({ ok: body !== undefined, json: () => Promise.resolve(body) }); }, Promise };
vm.createContext(ctx);
vm.runInContext(SRC.slice(s, e), ctx);
(async () => {
  await ctx.refreshCtOffNote();
  check(ctx.url === '/api/dashboard_public', 'reads the public body (every role)');
  check(el.hidden === true, 'no key: hidden');
  body = { ct_off_cal: true }; await ctx.refreshCtOffNote();
  check(el.hidden === false, 'ct_off_cal true: shown');
  body = { ct_off_cal: false }; await ctx.refreshCtOffNote();
  check(el.hidden === true, 'false: hidden');
  check(/\nrefreshCtOffNote\(\);\nsetInterval\(refreshCtOffNote, 60000\);/.test(SRC.slice(SRC.indexOf('function bootPage()'))), 'refreshed once a minute');
  check(/kcLeftText\(at\.est_remaining_s, undefined, at\.az_warmup_hold === true\)/.test(SRC), 'main page autotune card passes the warm-up flag');
  check(/kcLeftText\(rem, undefined, warmHold === true\)/.test(ZSRC) && /azLeftText\(p\.estRemainingS, p\.elapsedS, p\.warmHold\)/.test(ZSRC) && /warmHold: s\.az_warmup_hold === true/.test(ZSRC), 'zones page autotune card passes the warm-up flag');
  if (failed) { console.log(failed + ' failed'); process.exit(1); }
  console.log('all passed');
})();
