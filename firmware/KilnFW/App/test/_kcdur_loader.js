/* _kcdur_loader.js -- shared helper (not a test): installs app.js's real kcDur / kcDoneAround / kcLeftText (the KCDUR block) on a window-like object.
 * Excluded from check_page_js_tests.ps1 like _drivers_layout.js. */
'use strict';
const fs = require('fs');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
function loadKcDur(win) {
  const src = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'app.js'), 'utf8');
  const m = src.match(/KCDUR_BEGIN([\s\S]*?)KCDUR_END/);
  if (!m) throw new Error('KCDUR block not found in app.js');
  new Function('window', m[1])(win);
  return win;
}
module.exports = { loadKcDur };
