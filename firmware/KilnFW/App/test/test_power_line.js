/* Dashboard "Power: ..." line (owner 2026-12-26): status power_w, whole watts under 1000 W, kW with one decimal from 1000 W, hidden without a valid
 * value, with the safety link down, or when the poll failed; public (logged out) like the rest of /api/status.
 * Run: node firmware/KilnFW/App/test/test_power_line.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const MAIN = fs.readFileSync(resolveDriverFile(DIR, 'main_page.html'), 'utf8');
const STATUS_C = fs.readFileSync(resolveDriverFile(DIR, 'dashboard_status_http.c'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function fn(name) {
  const lines = MAIN.split('\n'); const raw = (l) => l.replace(/\r$/, '');
  const a = lines.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = -1; for (let i = a + 1; i < lines.length; i++) if (raw(lines[i]) === '}') { b = i; break; }
  return lines.slice(a, b + 1).join('\n');
}
const el = { hidden: true, textContent: '' };
const ctx = { document: { getElementById: (id) => (id === 'powerLine' ? el : null) }, Math, isFinite };
vm.createContext(ctx);
['powerLineText', 'renderPowerLine'].forEach((n) => vm.runInContext(fn(n), ctx));
const show = (d) => { ctx.d = d; vm.runInContext('renderPowerLine(d)', ctx); return el.hidden ? null : el.textContent; };
const up = (w) => ({ safety_ready: true, power_w: w });
assert(show(up(null)) === null, 'null power_w: no line');
assert(show(up(0)) === 'Power: 0 W (2 min average)', 'a valid 0 W shows "0 W"');
assert(show(up(850)) === 'Power: 850 W (2 min average)', '850 W shows whole watts');
assert(show(up(999.6)) === 'Power: 1.0 kW (2 min average)', '999.6 W rounds into the kW form, never "1000 W"');
assert(show(up(6630)) === 'Power: 6.6 kW (2 min average)', '6630 W shows "6.6 kW"');
assert(show(up(undefined)) === null && show(up(NaN)) === null && show(up(-5)) === null && show(up('6630')) === null, 'missing, NaN, negative and non-number values show nothing');
assert(show(null) === null, 'a failed poll (no status) hides a number that was showing');
show(up(850)); assert(show({ safety_ready: false, power_w: 850 }) === null, 'safety link down: hidden');
show(up(850)); assert(show(up(null)) === null && el.hidden === true, 'a line showing 850 W is hidden again by the next poll without a value');
assert(show(up(1200)) === 'Power: 1.2 kW (2 min average)' && el.textContent === 'Power: 1.2 kW (2 min average)', 'updated in place on the next poll');
assert(/id="powerLine"[^>]*title="Average over the last 2 minutes, from the current sensors"/.test(MAIN), 'the tooltip says what the number is (a 2 minute average, V x mean amps; SaftyFW current_sense.c CS_POWER_WINDOW_S)');
assert(/costFromPoll\(data, st\);\s*renderPowerLine\(data\);[^\n]*\n\s*if \(data\)/.test(MAIN), 'every poll updates the line, also a failed one (data null)');
// logged out: power_w is emitted before the first admin-only block of the status body
const iPow = STATUS_C.indexOf('"power_w\\":%s'), iAdmin = STATUS_C.indexOf('http_auth_caller_is_admin(req)');
assert(iPow > 0 && iAdmin > iPow && !/is_admin|auth_policy_web_enabled/.test(STATUS_C.slice(STATUS_C.indexOf('dashboard_format') >= 0 ? 0 : 0, iPow).replace(/#include[^\n]*\n[^\n]*\n/g, '').replace(/\/\*[\s\S]*?\*\//g, '')), 'logged out: power_w is in the public part of /api/status (before any admin check)');
console.log(passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);
