/* OFFSETWARN: app.js window.kcCalOffset (the note beside an offset field and the start-check lines) and its wiring in the pages.
 * Run: node firmware/KilnFW/App/test/test_cal_offset_warn.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const dir = resolveDriversDir(__dirname);
const rd = (f) => fs.readFileSync(resolveDriverFile(dir, f), 'utf8').replace(/\r/g, '');
const APP = rd('app.js');
let failed = 0;
function ok(c, l) { console.log((c ? 'PASS: ' : 'FAIL: ') + l); if (!c) failed++; }

const a = APP.indexOf('window.kcUnit = (function () {');
const b = APP.indexOf('\n  })();', a) + '\n  })();'.length;
const c0 = APP.indexOf('window.kcCalOffset = (function () {');
const c1 = APP.indexOf('\n  })();', c0) + '\n  })();'.length;
ok(a > 0 && c0 > b && c1 > c0, 'sanity: found kcUnit and kcCalOffset in app.js');
const sb = { Event: function (t) { this.type = t; }, fetch: () => Promise.resolve({}), console: { warn() {}, log() {} } };
sb.window = sb; sb.dispatchEvent = () => {};
vm.createContext(sb);
vm.runInContext(APP.slice(a, b) + APP.slice(c0, c1), sb);
const U = sb.kcUnit;
const nb = (x) => String(x).replace(/\u00a0/g, ' '); // kcUnit.fmt joins the number and the unit with a no-break space
const K = { note: (c) => nb(sb.kcCalOffset.note(c)), startList: sb.kcCalOffset.startList, startLines: (l, f) => sb.kcCalOffset.startLines(l, f).map(nb) };

ok(K.note(25) === '' && K.note(-25) === '' && K.note(0) === '', '25.0 and -25.0: no note');
ok(K.note(25.1) !== '' && K.note(-25.1) !== '', '25.1 and -25.1: a note');
ok(K.note(NaN) === '' && K.note(undefined) === '' && K.note(null) === '', 'no number: no note');
const exact = 'An offset of 40.0 °C is more than 25 °C. A correction this large usually means a wrong thermocouple type, a bad connection or a thermocouple not fully in the kiln, and the firing may stop by itself. You can still save it.';

ok(K.note(40) === exact, 'exact text in Celsius');
ok(K.note(-40).indexOf('An offset of -40.0 °C is more than 25 °C.') === 0, 'negative value shown with its sign');
U.updateFromStatus({ temp_unit: 'F' });
ok(K.note(25.1).indexOf('more than 45 °F.') > 0, 'Fahrenheit: the limit is a difference, 45 F (never 77 F)');
ok(K.note(40).indexOf('An offset of 72.0 °F') === 0 && K.note(40).indexOf('77') < 0, 'Fahrenheit: 40 C difference is 72 F');

const Z = (name, off, tm) => ({ name: name, cal_offset_c: off, thermo_mask: tm });
const zones = [Z('Top', 10, 1), Z('Middle', -30, 2), Z('Bottom', 40, 4)];
const names = (zi) => zones[zi].name;
let l = K.startList(zones, 7, 3);
ok(l.length === 2 && l[0].zone === 1 && l[0].c === -30 && l[1].zone === 2, 'several zones: the two over the limit, in order');
ok(K.startList(zones, 0, 3).length === 0, 'profile zone mask 0 means no zone (the LCD says the same)');
ok(K.startList(zones, 1, 3).length === 0, 'a zone not in the firing is not judged');
ok(K.startList(zones, 7, 2).length === 1, 'a zone past the thermocouple count is not judged');
ok(K.startList([Z('A', 40, 0), Z('B', 40, 8)], 3, 2).length === 0, 'no thermocouple (0) or the safety board\'s (8): not judged');
ok(K.startList([Z('A', 25, 1)], 1, 1).length === 0 && K.startList([Z('A', 25.1, 1)], 1, 1).length === 1, 'start list: 25.0 none, 25.1 one');
ok(K.startList([{ name: 'P', cal_over_c: 33.5, thermo_mask: 1 }], 1, 1).length === 1, 'public list: cal_over_c counts');
U.updateFromStatus({ temp_unit: 'C' });
const lines = K.startLines(K.startList(zones, 7, 3), names);
ok(lines.length === 2 && lines[0] === 'Middle: the calibration offset of -30.0 °C is more than 25 °C. A correction this large usually means a wrong thermocouple type, a bad connection or a thermocouple not fully in the kiln, and the firing may stop by itself.', 'start line names the zone, exact text');
U.updateFromStatus({ temp_unit: 'F' });
const lf = K.startLines(K.startList(zones, 7, 3), names);
ok(lf[0].indexOf('Middle: the calibration offset of -54.0 °F is more than 45 °F.') === 0 && lf[1].indexOf('offset of 72.0 °F') > 0, 'start line in Fahrenheit: differences (-30 C = -54 F, 40 C = 72 F, limit 45 F)');
U.updateFromStatus({ temp_unit: 'C' });
ok(K.startLines([], names).length === 0 && K.startLines(null, names).length === 0, 'none: no lines');

/* wiring */
const pages = { 'zones_page.html': /class="cal" data-caloff="1"/, 'setup_wizard_page.html': /class="s3cal" data-caloff="1"/, 'safety_commissioning_page.html': /f\.id === 266 \? ' data-caloff="1"'/ };
for (const p of Object.keys(pages)) ok(pages[p].test(rd(p)), p + ': the offset field is marked');
ok(/id="s7TcOffset" data-caloff="1"/.test(rd('setup_wizard_page.html')), 'wizard step 7: the safety offset field is marked');
const MAIN = rd('main_page.html');
ok(MAIN.indexOf('window.kcCalOffset.startLines(') > MAIN.indexOf('function startButtonFlow') && MAIN.indexOf("cow.forEach(function (t) { noModel += '<p class=\"warn\">' + window.kcEscapeHtml(t) + '</p>'; });") > 0 && /openFeasStartPopup\(startName, summary/.test(MAIN), 'startButtonFlow adds the lines to the start popup (a warning, no refusal)');
if (failed) { console.log(failed + ' failed'); process.exit(1); }
console.log('all passed');
