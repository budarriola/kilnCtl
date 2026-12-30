/* _kcunit_real.js -- shared helper (not a test): builds app.js's REAL window.kcUnit in a vm so a
 * page test can hand it to a page sandbox (opts.extra.kcUnit / sandbox.window.kcUnit), optionally
 * already switched to Fahrenheit. Excluded from the page-test runner like _page_vm.js. */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');

function makeKcUnit(unit) {
  const app = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'app.js'), 'utf8');
  const start = app.indexOf('window.kcUnit = (function () {');
  const tail = '\n  })();';
  const end = app.indexOf(tail, start);
  if (start < 0 || end < 0) throw new Error('kcUnit IIFE not found in app.js');
  const sb = { Event: function (t) { this.type = t; }, fetch: () => Promise.resolve({ ok: true }), console: { warn() {}, log() {} } };
  sb.window = sb;
  sb.dispatchEvent = () => {};
  vm.createContext(sb);
  vm.runInContext(app.slice(start, end + tail.length), sb);
  if (unit === 'f') sb.kcUnit.updateFromStatus({ temp_unit: 'F' });
  return sb.kcUnit;
}
/* zones_page.html's kg-units helper block (kgT/kgU/kgV/kgPostC/kgApply...), verbatim, for tests that
 * evaluate fragments of the page in their own sandbox. */
function kgUnitsSrc(pageText) {
  const s = pageText.replace(/\r/g, '');
  const a = s.indexOf('/* kg-units-begin');
  const b = s.indexOf('/* kg-units-end */');
  if (a < 0 || b < a) throw new Error('kg-units block not found in zones_page.html');
  return s.slice(a, b);
}
module.exports = { makeKcUnit, kgUnitsSrc };
