/* Node-only test (F4, test audit 2026-12-27): when the board refuses a profile save with something that is not JSON
 * (an old plain-text 400, a proxy page) or with the 413 "too large" answer, profiles_page.html must say so in plain words
 * and must NOT fall into the catch that prints "could not reach the board" (a lost connection). Runs the page's own
 * readAnswer() (extracted from the source) against fake responses, and pins that Save and Import both use it.
 * Run: node firmware/KilnFW/App/test/test_profiles_save_refusal_text.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const dir = resolveDriversDir(__dirname);
const src = fs.readFileSync(resolveDriverFile(dir, 'profiles_page.html'), 'utf8');

let failed = 0;
function check(cond, label) { console.log((cond ? 'PASS: ' : 'FAIL: ') + label); if (!cond) failed++; }

const m = src.match(/function readAnswer\(r\) \{[\s\S]*?\r?\n\}\r?\n/);
check(!!m, 'profiles_page.html defines readAnswer()');
const ctx = {};
vm.createContext(ctx);
vm.runInContext(m[0], ctx);
const resp = (status, text) => ({ status: status, ok: status >= 200 && status < 300, text: () => Promise.resolve(text) });

(async () => {
  let a = await ctx.readAnswer(resp(413, '{"ok":false,"error":"profile_too_large","reason":"This profile is too large for the board to accept."}'));
  check(a.ok === false && a.data.reason === 'This profile is too large for the board to accept.', 'a JSON 413 keeps the board reason');
  a = await ctx.readAnswer(resp(400, 'body missing or too large'));
  check(a.ok === false && /refused the request \(HTTP 400: body missing or too large\)/.test(a.data.error), 'a plain-text 400 is reported as a refusal with its text, not thrown');
  a = await ctx.readAnswer(resp(413, 'Request Entity Too Large'));
  check(/too large for the board/.test(a.data.error) && !/reach/.test(a.data.error), 'a non-JSON 413 says the profile is too large');
  a = await ctx.readAnswer(resp(200, ''));
  check(a.ok === true && /Reload the list to see whether it was saved/.test(a.data.error) && !/refused/.test(a.data.error), 'a 200 with a body the page cannot read does not claim a refusal');
  a = await ctx.readAnswer(resp(200, '{"ok":true,"id":3}'));
  check(a.ok === true && a.data.id === 3, 'a normal JSON answer is passed through');
  // The page shows data.reason || data.error for a refusal; the catch (lost connection) only runs when fetch itself rejects.
  check(/return readAnswer\(r\);[\s\S]{0,300}profile_changed/.test(src), 'Save reads its answer through readAnswer');
  check((src.match(/return readAnswer\(r\);/g) || []).length === 4, 'all four JSON answers of the page (copy, bundle import, import, save) use readAnswer');
  check(!/r\.json\(\)\.then\(function \((d|data)\) \{ return \{ ok: r\.ok/.test(src), 'no r.json() reader remains that turns a non-JSON refusal into "could not reach the board"');
  console.log(failed ? 'FAILED: ' + failed : 'ALL PASSED');
  process.exit(failed ? 1 : 0);
})();
