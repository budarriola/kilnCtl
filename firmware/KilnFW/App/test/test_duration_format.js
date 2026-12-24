/* WEBAT: the shared duration / completion-time formatters in app.js (owner 2026-12-24: "dont show estimates in only minuts if it is longer than an hour ...
 * also give a estmated compleation time in 12 hour format"). Independent of the machine's time zone: every Date is built from local fields.
 * Run: node test_duration_format.js */
'use strict';
const fs = require('fs');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { loadKcDur } = require('./_kcdur_loader.js');
const w = loadKcDur({});
let failed = 0;
function assert(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
const eq = (a, b, l) => assert(a === b, l + ' (got ' + JSON.stringify(a) + ')');
// ---- kcDur
eq(w.kcDur(59 * 60), '59 min', '59 min');
eq(w.kcDur(60 * 60), '1 h', '60 min is 1 h, never "60 min"');
eq(w.kcDur(61 * 60), '1 h 1 min', '61 min');
eq(w.kcDur(800 * 60), '13 h 20 min', '800 min');
eq(w.kcDur(863 * 60 + 36), '14 h 24 min', '863 min 36 s rounds to the minute');
eq(w.kcDur(0), '0 s', '0');
eq(w.kcDur(45), '45 s', 'under a minute');
eq(w.kcDur(125), '2 min 5 s', 'seconds kept under 10 minutes');
eq(w.kcDur(599), '9 min 59 s', '599 s keeps its seconds');
eq(w.kcDur(600), '10 min', '10 min: no seconds');
eq(w.kcDur(45 * 60 + 29), '45 min', '45 min 29 s');
eq(w.kcDur(3599.6), '1 h', 'rounding at the hour boundary gives 1 h, not 59 min 60 s or 1 h 60 min');
eq(w.kcDur(3570), '1 h', '59.5 min rounds up across the boundary cleanly');
eq(w.kcDur(7199), '2 h', '1 h 59 min 59 s rounds to 2 h, never "1 h 60 min"');
eq(w.kcDur(null) + w.kcDur(undefined) + w.kcDur('') + w.kcDur(NaN) + w.kcDur('abc') + w.kcDur(-5) + w.kcDur(Infinity), '', 'unknown, NaN, text, negative and infinite give empty');
let bad = 0;
for (let s = 0; s <= 200000; s += 7) { const t = w.kcDur(s); if (/(^|\s)(6[0-9]|[7-9][0-9]|[1-9][0-9]{2,}) min/.test(t) || /\b60 min\b/.test(t)) bad++; }
assert(bad === 0, 'no value of 60 minutes or more is ever shown in minutes (' + bad + ' bad in a 28572-value sweep)');
// ---- kcDoneAround (12-hour clock, viewer-local, same day or weekday)
const at = (y, mo, d, h, mi) => new Date(y, mo - 1, d, h, mi, 0).getTime();
const NOW = at(2026, 12, 24, 17, 5); // Thursday 24 Dec 2026, 5:05 PM local
eq(w.kcDoneAround(30 * 60, NOW), '5:35 PM', 'same day, PM');
eq(w.kcDoneAround(55 * 60, NOW), '6:00 PM', 'on the hour');
eq(w.kcDoneAround(6 * 3600 + 55 * 60, NOW), 'Fri 12:00 AM', 'midnight is 12:00 AM and falls on the next day (weekday shown)');
eq(w.kcDoneAround(7 * 3600 + 55 * 60, NOW), 'Fri 1:00 AM', 'next day shows the weekday');
eq(w.kcDoneAround(19 * 3600 + 55 * 60, NOW), 'Fri 1:00 PM', 'noon hour is PM');
eq(w.kcDoneAround(18 * 3600 + 55 * 60, NOW), 'Fri 12:00 PM', 'noon is 12:00 PM');
eq(w.kcDoneAround(0, at(2026, 12, 24, 0, 5)), '12:05 AM', 'just after midnight is 12:05 AM');
eq(w.kcDoneAround(5 * 60, at(2026, 12, 24, 9, 0)), '9:05 AM', 'single-digit hour has no leading zero, minutes are padded');
eq(w.kcDoneAround(3 * 86400, NOW), 'Sun 5:05 PM', 'three days on shows its weekday');
eq(w.kcDoneAround(null, NOW) + w.kcDoneAround(undefined, NOW) + w.kcDoneAround('x', NOW) + w.kcDoneAround(-1, NOW), '', 'unknown remaining time gives no clock');
// ---- kcLeftText
eq(w.kcLeftText(800 * 60, NOW), '13 h 20 min left, done around Fri 6:25 AM', '800 min left, with the completion time');
eq(w.kcLeftText(45 * 60, NOW), '45 min left, done around 5:50 PM', '45 min left');
eq(w.kcLeftText(null, NOW), '', 'unknown remaining time gives no text');
// ---- wiring: the pages use the shared helper, no hand-made minutes left
const D = resolveDriversDir(__dirname);
const rd = (f) => fs.readFileSync(resolveDriverFile(D, f), 'utf8');
const MAIN = rd('main_page.html'), ZONES = rd('zones_page.html');
assert(/function fmtDuration\(s\) \{\s*return window\.kcDur\(s\);/.test(MAIN), 'dashboard fmtDuration (elapsed, dwell, stretch, held) is the shared formatter');
assert(/window\.kcLeftText\(st\.remaining_s\)/.test(MAIN) && /window\.kcLeftText\(at\.est_remaining_s\)/.test(MAIN), 'dashboard progress line and autotune banner use the shared remaining-time text');
assert(/window\.kcLeftText\(rem\)/.test(ZONES) && /return window\.kcDur\(s\);/.test(ZONES), 'zones page remaining-time and firing-stats elapsed use the shared formatter');
assert(!/Math\.round\(at\.est_remaining_s \/ 60\) \+ ' min left'/.test(MAIN) && !/Math\.round\(rem \/ 60\) \+ ' min left'/.test(ZONES), 'no hand-made "N min left" remains');
console.log(failed ? 'FAILED ' + failed : 'all passed');
process.exit(failed ? 1 : 0);
