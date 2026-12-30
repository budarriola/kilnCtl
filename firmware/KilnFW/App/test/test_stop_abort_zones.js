/* The zones page Stop (single-zone and all-zones autotune) asks, then posts the plain abort straight away and reports the board's reply (M3 / L3 / L4).
 * Real functions are extracted from zones_page.html. Run: node firmware/KilnFW/App/test/test_stop_abort_zones.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const Z = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'zones_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function fn(name) {
  const lines = Z.split('\n'); const raw = (l) => l.replace(/\r$/, '');
  const a = lines.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = a; if (!/^function .*\}\s*$/.test(raw(lines[a]))) { for (let i = a + 1; i < lines.length; i++) if (raw(lines[i]) === '}') { b = i; break; } }
  return lines.slice(a, b + 1).join('\n');
}
let calls = [], answer = null, confirmMode = 'ok', polls = 0;
const ctx = { window: {}, Promise, console, polls: 0, setTimeout, clearTimeout,
  pollAutotune() { polls++; },
  fetch: (url, o) => { calls.push({ url, method: o && o.method });
    if (answer.reject) return Promise.reject(answer.reject);
    return Promise.resolve({ ok: answer.ok, status: answer.status || 200, text: () => Promise.resolve(answer.text) }); } };
vm.createContext(ctx);
vm.runInContext('var atAsking = false; var AT_STOP_TEXT = "x"; var AT_ENDED_TEXT = "The run had already ended. Nothing was aborted.";', ctx);
['azErrorText', 'atAskConfirm', 'atAbortFailText', 'atConfirmedAbort'].forEach((n) => vm.runInContext(fn(n), ctx));
const setConfirm = (m) => { ctx.window.kcConfirm = m === 'missing' ? undefined : m === 'throw' ? () => { throw new Error('x'); } : m === 'reject' ? () => Promise.reject(new Error('x')) : () => Promise.resolve(m === 'ok'); };
ctx.window.kcIsAuthCancelled = (e) => !!e && e.name === 'AuthCancelled';
async function go(ans, mode) {
  calls = []; answer = ans; setConfirm(mode || 'ok'); polls = 0;
  const out = { fail: null, ended: false };
  ctx.onFail = (c, t) => { out.fail = [c, t]; }; ctx.onEnded = () => { out.ended = true; };
  await vm.runInContext('atConfirmedAbort(onFail, onEnded)', ctx);
  out.asking = vm.runInContext('atAsking', ctx);
  return out;
}
let finished = false;
process.on('exit', () => { if (!finished) { console.log('FAIL: the test did not finish: a request or dialog never settled'); process.exitCode = 1; } });
(async () => {
  let o = await go({ ok: true, text: 'ok: no run active' });
  assert(calls.length === 1 && calls[0].url === '/api/autotune/abort' && calls[0].method === 'POST' && o.ended && !o.fail, 'zones: 200 "ok: no run active" is reported as ended after one plain POST');
  o = await go({ ok: true, text: 'ok' });
  assert(calls.length === 1 && !o.ended && !o.fail && polls === 1, 'zones: 200 "ok" is a plain success');
  o = await go({ ok: false, status: 500, text: '{"error":"boom"}' });
  assert(o.fail && o.fail[0] === 500 && !o.ended, 'zones: a 500 reply is a failure, never "ended"');
  o = await go({ ok: false, status: 409, text: 'mode gate' });
  assert(o.fail && o.fail[0] === 409 && !o.ended, 'zones: a 409 reply is a failure');
  o = await go({ reject: new Error('net') });
  assert(o.fail && o.fail[0] === 0 && vm.runInContext('atAbortFailText(0, "", "Abort")', ctx) === 'Abort failed: could not reach the board.', 'zones: a network reject is "could not reach the board"');
  o = await go({ reject: { name: 'AuthCancelled' } });
  assert(o.fail && o.fail[0] === -1 && vm.runInContext('atAbortFailText(-1, "", "Abort")', ctx) === 'Sign-in cancelled. Nothing was changed.' && calls.length === 1, 'L3: a cancelled sign-in stops with its own text (no "could not reach", no second prompt)');
  o = await go({ ok: true, text: 'ok' }, 'missing');
  assert(calls.length === 1 && o.asking === false, 'L4: kcConfirm missing: the abort goes out and the flag clears');
  o = await go({ ok: true, text: 'ok' }, 'throw');
  assert(calls.length === 1 && o.asking === false, 'L4: kcConfirm throwing: the abort goes out and the flag clears');
  o = await go({ ok: true, text: 'ok' }, 'reject');
  assert(calls.length === 1 && o.asking === false, 'L6: kcConfirm rejecting counts as a broken dialog: the abort goes out and the flag clears');
  { // Discard/Accept never go out on a broken dialog
    const r = vm.runInContext('(function () { var out = []; atAskConfirm("x", {}).then(function (v) { out.push(v); }); return out; })()', ctx);
    await new Promise((res) => setImmediate(res));
    assert(r[0] === 'unavailable' && /ok === true/.test(Z.replace(/\r/g, '')), 'L6: a rejected dialog answers unavailable, and Discard needs an explicit true');
  }
  o = await go({ ok: true, text: 'ok' }, 'cancel');
  assert(calls.length === 0 && o.asking === false, 'a cancelled dialog sends nothing');
  assert(!/fetch\('\/api\/autotune'\)/.test(fn('atConfirmedAbort')), 'no re-check GET before the abort');
  assert(/atAskConfirm\([^)]*\)\.then\(function \(ok\) \{\s*if \(ok !== true\) return;[\s\S]{0,900}azDoDiscard\(st\)/.test(Z.replace(/\r/g, '')), 'zones: Discard goes out only on an explicit OK');
  { const W = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'setup_wizard_page.html'), 'utf8');
    assert(/No answer from the board\. Check the run state\./.test(W) && !/abort was NOT sent/i.test(W), 'L-2: the wizard sweep Abort says "No answer from the board" when the outcome is unknown');
    assert(/No answer from the board\. Check the run state\./.test(Z) && !/Abort was NOT sent \(network error\)/.test(Z), 'L-2: the zones sweep Abort says "No answer from the board" when the outcome is unknown'); }
  finished = true;
  console.log(passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();
