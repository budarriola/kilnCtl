/* Node-only test for main_page.html's fetchProfileFeas(): one shared GET /api/profile per program, a refresh when the tab is looked at again,
 * and the start confirmation not waiting for a profile read that never answers.
 * Run: node firmware/KilnFW/App/test/test_profile_feas_share.js   (exit 0 all-pass, 1 otherwise) */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function slice(a, b) {
  const s = SRC.indexOf(a), e = SRC.indexOf(b);
  if (s < 0 || e < 0 || e < s) throw new Error('marker not found: ' + a + ' .. ' + b);
  return SRC.slice(s, e);
}
const listeners = {};
const urls = [];
let answers = [];
const ctx = {
  Promise, console, setTimeout, clearTimeout,
  document: { hidden: false, addEventListener: (n, f) => { listeners['d' + n] = f; } },
  window: { addEventListener: (n, f) => { listeners['w' + n] = f; } },
  fetch: (u) => { urls.push(u); return new Promise((res) => answers.push(() => res({ ok: true, json: () => Promise.resolve({ top: urls.length }) }))); },
  updateProfileFeasIcon: () => { ctx.icons++; }, updateProfileLimitIcon: () => { ctx.icons++; }, icons: 0,
};
vm.createContext(ctx);
vm.runInContext(slice('var profileFeasCache = {};', '// Same two verdicts profiles_page.html marks'), ctx);
process.exitCode = 1; // a promise that never settles must not end as a pass
(async () => {
  const ps = vm.runInContext('Promise.all([fetchProfileFeas(1), fetchProfileFeas(1), fetchProfileFeas(1)])', ctx);
  assert(urls.length === 1, 'three asks for one program send one request');
  while (answers.length) answers.shift()();
  const r = await ps;
  assert(r[0] && r[0] === r[1] && r[1] === r[2], 'all three get the same answer');
  await vm.runInContext('fetchProfileFeas(1)', ctx);
  assert(urls.length === 1, 'a read program is not asked again');
  assert(typeof listeners.dvisibilitychange === 'function' && typeof listeners.wfocus === 'function', 'visibility and focus are watched');
  listeners.wfocus();
  assert(ctx.icons === 2, 'a focus redraws the icons');
  const p2 = vm.runInContext('fetchProfileFeas(1)', ctx);
  assert(urls.length === 2, 'after a focus the program is read again');
  answers.shift()();
  await p2;
  ctx.document.hidden = true; listeners.dvisibilitychange(); assert(ctx.icons === 2, 'hiding the tab does nothing');
  ctx.document.hidden = false; listeners.dvisibilitychange(); assert(ctx.icons === 4, 'showing the tab redraws');
  assert(/startWithin\(fetchProfileFeas\(id\), null, START_ADVICE_TIMEOUT_MS\)/.test(SRC), 'proceedToStart() limits its own profile read');
  console.log(passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();
