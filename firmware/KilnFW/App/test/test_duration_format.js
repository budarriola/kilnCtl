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
eq(w.kcDoneAround(5 * 86400 + 3600, NOW), 'Tue 29 Dec 6:05 PM', 'from 6 days on the date is added (a weekday alone is ambiguous)');
eq(w.kcDoneAround(5 * 86400, NOW), 'Tue 5:05 PM', 'under 6 days the weekday alone');
eq(w.kcDoneAround(null, NOW) + w.kcDoneAround(undefined, NOW) + w.kcDoneAround('x', NOW) + w.kcDoneAround(-1, NOW), '', 'unknown remaining time gives no clock');
// ---- kcLeftText
eq(w.kcLeftText(800 * 60, NOW), '13 h 20 min left, done around Fri 6:25 AM', '800 min left, with the completion time');
eq(w.kcLeftText(45 * 60, NOW), '45 min left, done around 5:50 PM', '45 min left');
eq(w.kcLeftText(null, NOW), '', 'unknown remaining time gives no text');
eq(w.kcLeftText(45 * 60, NOW, true), '45 min left, done around 5:50 PM, maybe sooner (the warm-up hold can end early)', 'ATCANDLE-L5: the hold may end early: maybe sooner, no promise of a latest time');
eq(w.kcLeftText(800 * 60, NOW, false, true), 'about 13 h 20 min left, done around Fri 6:25 AM', 'G4SAG-R1 M6: counted from the measured climb of a put-off firing: about');
eq(w.kcLeftText(800 * 60, NOW, false, false), '13 h 20 min left, done around Fri 6:25 AM', 'G4SAG-R1 M6: no flag, no about');
eq(w.kcLeftText(800 * 60, NOW, undefined, undefined), '13 h 20 min left, done around Fri 6:25 AM', 'G4SAG-R1 M6: an old caller (three arguments) is unchanged');
eq(w.kcLeftText(null, NOW, true), '', 'ATCANDLE-L5: unknown stays empty too');
// ---- kcAtHoldText (ATDWELL-A: the autotune hold sentence; est = testing + wait to the next check, max_left = latest end of the hold, relay_need = testing alone)
const NOW2 = at(2026, 12, 26, 0, 59); // 12:59 AM
eq(w.kcAtHoldText({ est_remaining_s: 4500 + 300, az_dwell_max_left_s: 3 * 3600 + 25 * 60, az_relay_need_s: 4500 }, NOW2),
   'Holding until the heat settles. The hold ends by about 4:24 AM at the latest, then about 1 h 15 min of testing. The run finishes between 2:19 AM and 5:39 AM.', 'hold sentence: 12-hour clock, h and min, finish as a range when the ends differ by over 15 min');
eq(w.kcAtHoldText({ est_remaining_s: 4500 + 300, az_dwell_max_left_s: 600, az_relay_need_s: 4500 }, NOW2),
   'Holding until the heat settles. The hold ends by about 1:09 AM at the latest, then about 1 h 15 min of testing. The run finishes around 2:24 AM.', 'hold sentence: one finish time when the two ends differ by 15 min or less');
eq(w.kcAtHoldText({ est_remaining_s: 4800, az_dwell_max_left_s: 3 * 3600, az_relay_need_s: 0 }, NOW2).indexOf('about 1 h 20 min of testing') > 0, true, 'hold sentence: without the testing time key the estimate stands in for it');
eq(w.kcAtHoldText({ est_remaining_s: 4800, az_dwell_max_left_s: 0, az_relay_need_s: 4500 }, NOW2) + w.kcAtHoldText({ est_remaining_s: 0, az_dwell_max_left_s: 600 }, NOW2) + w.kcAtHoldText({ est_remaining_s: 4800 }, NOW2) + w.kcAtHoldText(null, NOW2), '', 'hold sentence: no hold figures, no sentence (the old text stays)');
{   // finding 4: both ends are clamped to the 16 hour cap (57600 s minus elapsed) and the sentence says the testing is skipped when it does not fit
  const tx = w.kcAtHoldText({ est_remaining_s: 4800, az_dwell_max_left_s: 3 * 3600, az_relay_need_s: 4500, elapsed_s: 14 * 3600 }, NOW2); // cap left 7200 s
  eq(/testing is skipped when it does not fit before the 16 hour limit/.test(tx), true, 'hold sentence: the testing is skipped when it does not fit under the 16 hour limit');
  eq(/ends by about 2:59 AM at the latest\./.test(tx) && /finishes between 2:19 AM and 2:59 AM/.test(tx) && !/of testing/.test(tx), true, 'hold sentence: the latest end and the finish are clamped to the cap (12:59 AM + 2 h = 2:59 AM), no clock past it');
  const ty = w.kcAtHoldText({ est_remaining_s: 9000, az_dwell_max_left_s: 3 * 3600, az_relay_need_s: 4500, elapsed_s: 15 * 3600 + 2400 }, NOW2); // cap left 20 min, earliest end 2 h 30 min
  eq(/finishes around 1:19 AM/.test(ty), true, 'hold sentence: the earliest end past the cap is clamped too (no clock past the cap)');
}
{   // review L1: an earliest end above the latest one is capped at the latest (one clock, never 'between <later> and <earlier>')
  const tz = w.kcAtHoldText({ est_remaining_s: 4 * 3600, az_dwell_max_left_s: 6000, az_relay_need_s: 600, elapsed_s: 20000 }, NOW2);
  eq(/finishes around /.test(tz) && !/finishes between/.test(tz), true, 'hold sentence: an earliest end past the latest end is capped at it: one clock');
}
eq(/16 hour limit/.test(w.kcAtHoldText({ est_remaining_s: 4800, az_dwell_max_left_s: 3 * 3600, az_relay_need_s: 4500, elapsed_s: 9 * 3600 }, NOW2)), false, 'hold sentence: no limit note when it fits');
eq(/(6\d|[7-9]\d|\d{3,}) min/.test(w.kcAtHoldText({ est_remaining_s: 9000, az_dwell_max_left_s: 5 * 3600 + 3000, az_relay_need_s: 8000 }, NOW2)), false, 'hold sentence: no minutes-only duration of an hour or more');
// the same fields from the PUBLIC exec document of profile 255 (a logged-out viewer): identical sentence
const EX = { profile_id: 255, state: 'running', remaining_s: 4800, at_hold_max_left_s: 3 * 3600 + 25 * 60, at_relay_need_s: 4500, elapsed_s: 20000 };
eq(w.kcAtHoldText(w.kcAtHoldFields(EX), NOW2), w.kcAtHoldText({ est_remaining_s: 4800, az_dwell_max_left_s: 3 * 3600 + 25 * 60, az_relay_need_s: 4500, elapsed_s: 20000 }, NOW2), 'hold sentence: the public exec fields give the same sentence as the admin document');
eq(w.kcAtHoldFields(Object.assign({}, EX, { at_hold_max_left_s: 0 })) === null && w.kcAtHoldFields(Object.assign({}, EX, { profile_id: 3 })) === null && w.kcAtHoldFields(Object.assign({}, EX, { state: 'idle' })) === null && w.kcAtHoldFields(null) === null, true, 'hold fields: only a running autotune hold (profile 255, hold figures above 0)');
// ---- wiring: the pages use the shared helper, no hand-made minutes left
const D = resolveDriversDir(__dirname);
const rd = (f) => fs.readFileSync(resolveDriverFile(D, f), 'utf8');
const MAIN = rd('main_page.html'), ZONES = rd('zones_page.html');
assert(/function fmtDuration\(s\) \{\s*return window\.kcDur\(s\);/.test(MAIN), 'dashboard fmtDuration (elapsed, dwell, stretch, held) is the shared formatter');
assert(/window\.kcLeftText\(st\.remaining_s, undefined, st\.at_warmup_hold === true, !!\(st\.weak_release && st\.weak_release\.deferred_about\)\)/.test(MAIN) && /window\.kcLeftText\(at\.est_remaining_s, undefined, at\.az_warmup_hold === true\)/.test(MAIN) && /window\.kcAtHoldText\(\(typeof lastExecStatus/.test(MAIN), 'dashboard progress line and autotune banner use the shared remaining-time text');
assert(/window\.kcLeftText\(rem, undefined, warmHold === true\)/.test(ZONES) && /return window\.kcDur\(s\);/.test(ZONES), 'zones page remaining-time and firing-stats elapsed use the shared formatter');
assert(!/Math\.round\(at\.est_remaining_s \/ 60\) \+ ' min left'/.test(MAIN) && !/Math\.round\(rem \/ 60\) \+ ' min left'/.test(ZONES), 'no hand-made "N min left" remains');
console.log(failed ? 'FAILED ' + failed : 'all passed');
process.exit(failed ? 1 : 0);
