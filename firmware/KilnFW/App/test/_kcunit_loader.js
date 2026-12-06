/* _kcunit_loader.js -- shared helper (not a test): builds app.js's real
 * window.kcUnit in a throwaway vm so a page-script test can install it as
 * window.kcUnit and set the selected unit with kcUnit.updateFromStatus().
 * Excluded from check_page_js_tests.ps1 like _drivers_layout.js. */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');

function loadKcUnit(unit) {
  const APP = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'app.js'), 'utf8');
  const start = APP.indexOf('window.kcUnit = (function () {');
  const end = APP.indexOf('\n  })();', start) + '\n  })();'.length;
  if (start < 0 || end < start) throw new Error('kcUnit IIFE not found in app.js');
  const sb = {
    Event: function (t) { this.type = t; },
    fetch: () => Promise.resolve({ ok: true }),
    console: { warn() {}, log() {} },
    dispatchEvent() {},
  };
  sb.window = sb;
  vm.createContext(sb);
  vm.runInContext(APP.slice(start, end), sb);
  if (unit) sb.kcUnit.updateFromStatus({ temp_unit: unit });
  return sb.kcUnit;
}
module.exports = { loadKcUnit };
