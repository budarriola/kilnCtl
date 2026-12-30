/* Node-only test for the electricity-rates page (docs/ENERGY_RATES.md package r2):
 *   - app.js's kcRatePriceAt (the matching rule, shared with the dashboard cost card),
 *   - rates_page.html's pure form helpers (RATES_FORM block): price conversion, validation, POST body and JSON round trip.
 * Both blocks are extracted VERBATIM from the shipped files.
 * Run: node firmware/KilnFW/App/test/test_rates_page_ui.js     Exit 0 on all-pass, 1 otherwise. */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
if (!process.env.KC_RATES_TZ) {
  // The matching rule is LOCAL time: run the whole file under a zone with daylight saving, UTC, and a half-hour zone, so a UTC-for-local slip cannot pass.
  const { spawnSync } = require('child_process');
  let bad = 0;
  for (const tz of ['America/Los_Angeles', 'UTC', 'Asia/Kolkata']) {
    const r = spawnSync(process.execPath, [__filename], { env: Object.assign({}, process.env, { TZ: tz, KC_RATES_TZ: tz }), encoding: 'utf8' });
    const out = String(r.stdout || '');
    const last = out.trim().split('\n').pop();
    console.log('TZ=' + tz + ': ' + (r.status === 0 ? 'ok' : 'FAIL') + ' (' + last + ')');
    if (r.status !== 0) { bad++; console.log(out.split('\n').filter((l) => /^FAIL/.test(l)).join('\n') + String(r.stderr || '')); }
  }
  process.exit(bad ? 1 : 0);
}
const DIR = resolveDriversDir(__dirname);
const read = (f) => fs.readFileSync(resolveDriverFile(DIR, f), 'utf8');

let passed = 0, failed = 0;
function assert(cond, label) {
  if (cond) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); }
}
const eq = (a, b, label) => assert(JSON.stringify(a) === JSON.stringify(b), label + ' (got ' + JSON.stringify(a) + ')');

const win = {};
new Function('window', read('app.js').match(/KCDUR_BEGIN([\s\S]*?)KCDUR_END/)[1])(win);
new Function('window', read('app.js').match(/KCRATE_BEGIN([\s\S]*?)KCRATE_END/)[1])(win);
const at = win.kcRatePriceAt;
const html = read('rates_page.html');
const sb = { window: win };
vm.createContext(sb);
vm.runInContext(html.match(/RATES_FORM_BEGIN \*\/([\s\S]*?)\/\* RATES_FORM_END/)[1], sb);

// ---- kcRatePriceAt ----
const M = 4095, ALL = 127;
const sched = { default_price: 4000, entries: [
  { months: M, days: ALL, start_min: 960, end_min: 1260, price: 6000 },      // 4 PM to 9 PM every day
  { months: M, days: 31, start_min: 0, end_min: 360, price: 2000 },          // Mon-Fri midnight to 6 AM
  { months: M, days: ALL, start_min: 0, end_min: 1440, price: 3000 },        // everything else
] };
const D = (y, mo, d, h, mi) => new Date(y, mo - 1, d, h, mi || 0); // local time
// 2026-12-21 is a Monday, 2026-12-27 a Sunday
eq(at(sched, D(2026, 12, 21, 17)), { price: 6000, index: 0 }, 'first match wins (peak before all-day)');
eq(at(sched, D(2026, 12, 21, 3)), { price: 2000, index: 1 }, 'Monday 3 AM matches the weekday entry (bit 0 = Monday)');
eq(at(sched, D(2026, 12, 27, 3)), { price: 3000, index: 2 }, 'Sunday 3 AM is not a weekday (Sunday = bit 6, getDay() 0 maps to it)');
eq(at(sched, D(2026, 12, 26, 3)), { price: 3000, index: 2 }, 'Saturday 3 AM is not a weekday');
eq(at(sched, D(2026, 12, 25, 3)), { price: 2000, index: 1 }, 'Friday 3 AM is a weekday (bit 4)');
eq(at(sched, D(2026, 12, 21, 15, 59)), { price: 3000, index: 2 }, 'one minute before the start is outside');
eq(at(sched, D(2026, 12, 21, 16, 0)), { price: 6000, index: 0 }, 'start is inclusive');
eq(at(sched, D(2026, 12, 21, 20, 59)), { price: 6000, index: 0 }, 'last minute inside');
eq(at(sched, D(2026, 12, 21, 21, 0)), { price: 3000, index: 2 }, 'end is exclusive');
eq(at({ default_price: 4000, entries: [] }, D(2026, 5, 5, 5)), { price: 4000, index: -1 }, 'no entries: default applies');
eq(at({ default_price: 0, entries: [] }, D(2026, 5, 5, 5)), { price: 0, index: -1 }, 'default 0 means not set');
eq(at({ default_price: 1, entries: [{ months: 1, days: ALL, start_min: 0, end_min: 1440, price: 9 }] }, D(2026, 1, 31, 23, 59)),
   { price: 9, index: 0 }, 'January 31 matches month bit 0');
eq(at({ default_price: 1, entries: [{ months: 1, days: ALL, start_min: 0, end_min: 1440, price: 9 }] }, D(2026, 2, 1, 0, 0)),
   { price: 1, index: -1 }, 'February 1 is outside a January entry');
eq(at({ default_price: 1, entries: [{ months: 2048, days: ALL, start_min: 0, end_min: 1440, price: 9 }] }, D(2026, 12, 1, 0, 0)),
   { price: 9, index: 0 }, 'December is bit 11');
eq(at({ default_price: 1, entries: [{ months: M, days: ALL, start_min: 1380, end_min: 1440, price: 9 }] }, D(2026, 6, 6, 23, 59)),
   { price: 9, index: 0 }, 'an entry ending at 1440 covers 23:59');
eq(at(null, D(2026, 6, 6, 1)), { price: 0, index: -1 }, 'a missing schedule answers 0');

// ---- price conversion ----
eq(sb.rtParsePrice('0.4372'), { ok: true, units: 4372 }, '0.4372 -> 4372');
eq(sb.rtParsePrice(' .5 '), { ok: true, units: 5000 }, '.5 -> 5000');
eq(sb.rtParsePrice('1'), { ok: true, units: 10000 }, '1 -> 10000');
eq(sb.rtParsePrice('6'), { ok: true, units: 60000 }, '6 is the largest price');
assert(!sb.rtParsePrice('6.0001').ok, '6.0001 is above the range');
assert(!sb.rtParsePrice('0.43721').ok && /4 decimals/.test(sb.rtParsePrice('0.43721').err), 'more than 4 decimals is refused, not rounded');
assert(!sb.rtParsePrice('abc').ok && !sb.rtParsePrice('').ok && !sb.rtParsePrice('-1').ok && !sb.rtParsePrice('.').ok, 'non-numbers are refused');
eq(sb.rtFmtPrice(4372), '0.4372', 'format 4372');
eq(sb.rtFmtPrice(3000), '0.30', 'format 3000 keeps two decimals');
eq(sb.rtFmtPrice(60000), '6.00', 'format 60000');
eq(sb.rtFmtPrice(5), '0.0005', 'format 5');

// ---- times ----
eq(sb.rtParseTime('16:00', false), 960, 'start 16:00');
eq(sb.rtParseTime('00:00', true), 1440, 'end 00:00 is the end of the day');
eq(sb.rtParseTime('24:00', true), 1440, 'end 24:00 is the end of the day');
eq(sb.rtParseTime('00:00', false), 0, 'start 00:00 is midnight');
eq(sb.rtParseTime('24:00', false), null, 'start 24:00 is refused');
eq(sb.rtParseTime('12:60', true), null, 'minute 60 is refused');
eq(sb.rtTimeText(1440), '00:00', 'end of day shows as 00:00');
eq(sb.rtTimeText(965), '16:05', 'time text');
eq(sb.rtClock(960), '4:00 PM', '12-hour label');
eq(sb.rtClock(1440), 'midnight (end of day)', 'end of day label');

// ---- quick masks ----
assert((sb.RT_MONTHS_SUMMER | sb.RT_MONTHS_WINTER) === 4095 && (sb.RT_MONTHS_SUMMER & sb.RT_MONTHS_WINTER) === 0, 'summer and winter partition the year');
eq(sb.RT_MONTHS_SUMMER, (1 << 5) | (1 << 6) | (1 << 7) | (1 << 8) | (1 << 9), 'summer is June to October');
eq(sb.RT_DAYS_WEEKDAYS | sb.RT_DAYS_WEEKEND, 127, 'weekdays + weekend = all days');
eq(sb.RT_DAYS_WEEKEND, (1 << 5) | (1 << 6), 'weekend is Saturday and Sunday');

// ---- validation ----
const good = () => ({ currency: '$', note: 'plan', default_price: 4372, entries: [{ months: 4095, days: 127, start_min: 960, end_min: 1260, price: 6150 }] });
eq(sb.rtValidate(good()), '', 'a good model validates');
let m = good(); m.entries[0].end_min = 960;
assert(/end must be after the start/.test(sb.rtValidate(m)) && /two periods/.test(sb.rtValidate(m)), 'end equal to start: message names the two-period rule');
m = good(); m.entries[0].start_min = 1300;
assert(/end must be after/.test(sb.rtValidate(m)), 'a wrap past midnight is refused');
m = good(); m.entries[0].months = 0; assert(/Period 1: choose at least one month/.test(sb.rtValidate(m)), 'empty months');
m = good(); m.entries[0].days = 0; assert(/choose at least one day/.test(sb.rtValidate(m)), 'empty days');
m = good(); m.entries[0].price = 0; assert(/price must be above 0/.test(sb.rtValidate(m)), 'entry price 0');
m = good(); m.entries[0].price = 60001; assert(/price must be/.test(sb.rtValidate(m)), 'entry price over range');
m = good(); m.default_price = 60001; assert(/Default price/.test(sb.rtValidate(m)), 'default price over range');
m = good(); m.default_price = 0; eq(sb.rtValidate(m), '', 'default 0 is allowed');
m = good(); m.currency = ''; assert(/1 to 3/.test(sb.rtValidate(m)), 'empty currency');
m = good(); m.currency = 'ABCD'; assert(/1 to 3/.test(sb.rtValidate(m)), 'currency too long');
m = good(); m.currency = '  '; assert(/visible/.test(sb.rtValidate(m)), 'blank currency');
m = good(); m.note = 'x'.repeat(41); assert(/40/.test(sb.rtValidate(m)), 'note too long');
m = good(); m.note = 'x'.repeat(40); eq(sb.rtValidate(m), '', 'note of 40 is fine');
m = good(); m.note = 'a\tb'; assert(/control/.test(sb.rtValidate(m)), 'control character in note');
m = good(); m.entries = Array.from({ length: 25 }, () => good().entries[0]); assert(/At most 24/.test(sb.rtValidate(m)), '25 periods refused');

// ---- body and round trip ----
eq(sb.rtFormBody({ currency: '$', note: 'SDG&E TOU', default_price: 4372, entries: [
  { months: 4095, days: 127, start_min: 960, end_min: 1260, price: 6150 }, { months: 4095, days: 127, start_min: 0, end_min: 960, price: 3000 }] }),
  'currency=%24&note=SDG%26E%20TOU&default_price=4372&n=2&e0=4095%2C127%2C960%2C1260%2C6150&e1=4095%2C127%2C0%2C960%2C3000',
  'POST body follows docs/ENERGY_RATES.md');
const EUR = '\u20ac';
const big = { currency: 'n', note: 'n'.repeat(40), default_price: 4372, entries: [] };
for (let i = 0; i < 24; i++) big.entries.push({ months: 1 + i, days: 1 + (i % 127), start_min: i * 10, end_min: i * 10 + 5, price: 100 + i });
eq(sb.rtValidate(big), '', '24 periods validate');
assert(sb.rtFormBody(big).length <= sb.RT_BODY_MAX, 'a 24-period body fits the 2048-byte device limit');
const rt = sb.rtFromJson(JSON.parse(JSON.stringify(sb.rtToJson(big))));
assert(rt.ok, '24 rows: JSON round trip loads');
eq(JSON.parse(JSON.stringify(rt.model)), big, '24 rows: model survives to JSON and back');
eq(sb.rtFormBody(rt.model), sb.rtFormBody(big), '24 rows: same POST body after the round trip');
const getShape = { v: 1, currency: '$', note: '', default_price: 4372, entries: [], max_entries: 24, price_unit: 0.0001 };
assert(sb.rtFromJson(getShape).ok, 'the GET shape (with max_entries, price_unit) loads');
assert(!sb.rtFromJson({ v: 2, entries: [] }).ok && !sb.rtFromJson([]).ok && !sb.rtFromJson({ currency: '$' }).ok, 'bad JSON shapes are refused');
assert(!sb.rtFromJson({ v: 1, currency: '$', default_price: 1, entries: [{ months: 4095, days: 127, start_min: 100, end_min: 50, price: 5 }] }).ok, 'loading an invalid entry is refused');

// ---- now line ----
const nowModel = { currency: '$', note: '', default_price: 4000, entries: sched.entries };
eq(sb.rtNowText(nowModel, at(sched, D(2026, 12, 21, 17)), 4), '$0.60 per kWh, from period 1 (4:00 PM to 9:00 PM).', 'now line names the period');
eq(sb.rtNowText(nowModel, { price: 4000, index: -1 }, 4), '$0.40 per kWh, the default price (no period matches).', 'now line for the default');
assert(/no cost is shown/.test(sb.rtNowText(nowModel, { price: 0, index: -1 }, 4)), 'now line for an unset price');

// ---- worst-case body, measured: 3 x euro currency, 40 x euro note, 24 periods at maximum width ----
const worst = { currency: EUR.repeat(3), note: EUR.repeat(40), default_price: 60000, entries: [] };
for (let i = 0; i < 24; i++) worst.entries.push({ months: 4095, days: 127, start_min: 1439, end_min: 1440, price: 60000 });
eq(sb.rtValidate(worst), '', 'the worst-case schedule validates');
eq(sb.rtFormBody(worst).length, 1305, 'the worst-case body is exactly 1305 bytes (limit 2048)');
eq(sb.rtBodyError(sb.rtFormBody(worst)), '', 'and passes the size guard');
assert(/too large/.test(sb.rtBodyError('x'.repeat(2049))) && sb.rtBodyError('x'.repeat(2048)) === '', 'the size guard refuses 2049 bytes, accepts 2048');
eq(sb.rtFormBody({ currency: EUR, note: '\u00e9 &=', default_price: 1, entries: [] }), 'currency=%E2%82%AC&note=%C3%A9%20%26%3D&default_price=1&n=0',
   'non-ASCII text is percent-encoded as UTF-8 (encodeURIComponent, not escape)');

// ---- range and integer checks, one at a time ----
const one = (mut) => { const x = good(); Object.assign(x.entries[0], mut); return sb.rtValidate(x); };
assert(one({ start_min: -1 }) !== '' && one({ start_min: 1440 }) !== '' && one({ start_min: 1439, end_min: 1440 }) === '', 'start range 0..1439');
assert(one({ end_min: 0 }) !== '' && one({ end_min: 1441 }) !== '' && one({ start_min: 0, end_min: 1 }) === '', 'end range 1..1440');
assert(one({ months: 4096 }) !== '' && one({ months: 4095 }) === '' && one({ days: 128 }) !== '' && one({ days: 127 }) === '', 'month and day mask ranges');
assert(one({ price: 60000 }) === '' && one({ price: 60001 }) !== '' && one({ price: 1 }) === '' && one({ price: -5 }) !== '', 'price range 1..60000');
assert(/whole number/.test(one({ price: 1.5 })) && /Period 1: price/.test(one({ price: 1.5 })), 'a fractional price is refused naming the period and field');
assert(/whole number/.test(one({ start_min: 10.5 })) && /whole number/.test(one({ months: 1.5 })) && /whole number/.test(one({ days: '5' })) &&
       /whole number/.test(one({ end_min: NaN })), 'every entry field must be an integer number');
m = good(); m.default_price = 1.5; assert(sb.rtValidate(m) !== '', 'a fractional default price is refused');
m = good(); m.default_price = '5'; assert(sb.rtValidate(m) !== '', 'a text default price is refused');
// ---- text rules (device energy_rates.c next_cp / require_visible) ----
const cur = (c) => sb.rtValidate(Object.assign(good(), { currency: c }));
assert(cur('A B') !== '' && cur(' A') !== '' && cur('A\u00a0') !== '' && cur('$') === '' && cur('Fr.') === '', 'currency: any space or no-break space is refused, plain text is fine');
assert(cur('A\u0001') !== '' && cur('\u007f') !== '' && cur('\u0085') !== '' && cur('\u009f') !== '' && cur('\ufffe') !== '' && cur('\uffff') !== '', 'currency: control, DEL, C1 and U+FFFE/F are refused');
assert(cur('\ud83d\ude00') !== '' && /emoji/.test(cur('\ud83d\ude00')), 'currency: an emoji (surrogate pair) is refused');
const nt = (n) => sb.rtValidate(Object.assign(good(), { note: n }));
assert(nt('two words') === '' && nt('\ud83d\ude00') !== '' && nt('a\u007f') !== '' && nt('a\u0090') !== '' && nt('a\uffff') !== '', 'note: spaces fine; emoji, DEL, C1, U+FFFF refused');
// ---- price text ----
eq(sb.rtParsePrice('0,4372'), { ok: true, units: 4372 }, 'a single comma is the decimal point');
assert(!sb.rtParsePrice('1,000.5').ok && !sb.rtParsePrice('1,2,3').ok && !sb.rtParsePrice('0,43721').ok, 'other comma uses are refused; 5 decimals still refused');
// ---- import refusals name the period and field ----
const imp = (mut) => { const o = JSON.parse(JSON.stringify(sb.rtToJson(good()))); Object.assign(o.entries[0], mut); return sb.rtFromJson(o); };
assert(!imp({ price: '6150' }).ok && /Period 1: price \(price\) must be a whole number/.test(imp({ price: '6150' }).err), 'a text price in pasted JSON is refused naming period 1 and price');
assert(!imp({ start_min: 1.5 }).ok && /start time/.test(imp({ start_min: 1.5 }).err), 'a fractional start in pasted JSON is refused');
assert(!imp({ days: null }).ok && !imp({ months: undefined }).ok, 'a missing or null field is refused');
assert(!sb.rtFromJson({ v: 1, currency: '$', default_price: '5', entries: [] }).ok && !sb.rtFromJson({ v: 1, currency: 5, entries: [] }).ok, 'text default price and numeric currency are refused');
// ---- refusal texts ----
eq(sb.rtRefusalText(400, 'entries[3].end_min must be 1 to 1440 and greater than start_min').text, 'Period 4.end_min must be 1 to 1440 and greater than start_min', 'entries[N] reads as Period N+1');
const unr = sb.rtRefusalText(409, '{"ok":false,"error":"store_unreadable_at_boot","reason":"a stored setting ... cfg format ... ERASES"}');
assert(unr.unreadable && !/cfg format|ERASES/.test(unr.text), 'the unreadable-store 409 shows the page text, never the device reason');
eq(sb.rtRefusalText(409, 'A backup restore is in progress. Try again when it has finished.'), { text: 'A backup restore is in progress. Try again when it has finished.', unreadable: false }, 'the restore 409 text is shown as is');
eq(sb.rtRefusalText(500, '{"ok":false,"error":"could not be saved to flash"}').text, 'could not be saved to flash', 'a JSON error without a reason shows the error');
assert(sb.rtRefusalText(409, '{"ok":false,"error":"x","reason":"because"}').text === 'because', 'a JSON reason is shown');
assert(/HTTP 500/.test(sb.rtRefusalText(500, '').text), 'an empty body still says something');
// ---- rejected-file detection ----
const cfgOk = { degraded: ['energy_rates.dat'], files: [{ name: 'energy_rates.dat.bad' }] };
assert(sb.rtIsRejected(cfgOk) && !sb.rtIsRejected({ degraded: ['energy_rates.dat'], files: [] }) && !sb.rtIsRejected({ degraded: [], files: cfgOk.files }) && !sb.rtIsRejected(null),
       'rejected needs the store degraded AND its .bad copy');
// ---- clock ----
eq(win.kcClock12(0), '12:00 AM', 'kcClock12 midnight'); eq(win.kcClock12(720), '12:00 PM', 'kcClock12 noon'); eq(win.kcClock12(965), '4:05 PM', 'kcClock12 4:05 PM');
eq(win.kcDoneAround(3600, new Date(2026, 0, 5, 9, 30).getTime()), '10:30 AM', 'kcDoneAround uses the shared clock');

// ---- local time, not UTC: fixed local instants, whatever the zone ----
eq(at({ default_price: 1, entries: [{ months: M, days: ALL, start_min: 600, end_min: 601, price: 9 }] }, new Date(2026, 5, 6, 10, 0)).price, 9, 'a local 10:00 matches minute 600 in any time zone');
if (new Date(2026, 0, 5, 12).getTimezoneOffset() !== 0) {
  const d = new Date(2026, 0, 5, 0, 30); // local Monday 00:30; in UTC it is another hour (and possibly day)
  eq(at({ default_price: 1, entries: [{ months: M, days: 1, start_min: 0, end_min: 60, price: 9 }] }, d).price, 9, 'local Monday 00:30 matches, though the UTC clock reads differently');
}

// ---- kcRatePriceAt robustness ----
eq(at(sched, 12345), { price: 4000, index: -1 }, 'a number as the date gives the default price');
eq(at(sched, new Date(NaN)), { price: 4000, index: -1 }, 'an invalid Date gives the default price');
eq(at(sched, 'x'), { price: 4000, index: -1 }, 'a string as the date gives the default price');

// ---- kcRateSegments ----
const seg = win.kcRateSegments;
const T = (y, mo, d, h, mi) => new Date(y, mo - 1, d, h, mi || 0).getTime();
const sm = (a) => a.map((x) => [x.index, x.price, (x.toMs - x.fromMs) / 3600000]);
eq(seg(sched, T(2026, 12, 21, 15), T(2026, 12, 21, 15)), [], 'a zero-length span has no segments');
eq(seg(sched, T(2026, 12, 21, 16), T(2026, 12, 21, 15)), [], 'a reversed span has no segments');
eq(seg(sched, 'a', 5), [], 'a non-numeric span has no segments');
const cross = seg(sched, T(2026, 12, 21, 15), T(2026, 12, 22, 1));
eq(sm(cross), [[2, 3000, 1], [0, 6000, 5], [2, 3000, 3], [1, 2000, 1]], 'Monday 3 PM to Tuesday 1 AM splits at 4 PM, 9 PM and midnight');
assert(cross[0].fromMs === T(2026, 12, 21, 15) && cross[3].toMs === T(2026, 12, 22, 1) && cross.every((x, i) => i === 0 || x.fromMs === cross[i - 1].toMs), 'segments are contiguous and cover the span exactly');
const two = seg(sched, T(2026, 12, 21, 0), T(2026, 12, 23, 0));
eq(two.length, 8, '48 h: four pieces a day');
eq(two.reduce((a, x) => a + (x.toMs - x.fromMs), 0), T(2026, 12, 23, 0) - T(2026, 12, 21, 0), '48 h: the pieces sum to the span');
eq(seg(sched, T(2026, 12, 21, 16), T(2026, 12, 21, 16, 15)).length, 1, 'a 15-minute bucket inside one period is one segment');
eq(sm(seg(sched, T(2026, 12, 21, 20, 55), T(2026, 12, 21, 21, 10))), [[0, 6000, 5 / 60], [2, 3000, 10 / 60]], 'a 15-minute bucket is split at the 9 PM rate change');
eq(seg({ default_price: 0, entries: [] }, T(2026, 5, 5, 1), T(2026, 5, 5, 5)).map((x) => x.price), [0], 'no periods: one default segment');
if (process.env.KC_RATES_TZ === 'America/Los_Angeles') {
  const dst = { default_price: 5, entries: [{ months: M, days: ALL, start_min: 60, end_min: 150, price: 7 }] }; // 1:00 to 2:30 local
  const spring = seg(dst, T(2026, 3, 8, 0), T(2026, 3, 8, 6)); // 02:00 does not exist: 5 real hours
  eq(sm(spring), [[-1, 5, 1], [0, 7, 1], [-1, 5, 3]], 'skipped hour: 1:00 to the jump is one real hour, then the default');
  eq(spring.reduce((a, x) => a + (x.toMs - x.fromMs), 0) / 3600000, 5, 'skipped hour: the day to 6 AM is 5 real hours');
  const fall = seg(dst, T(2026, 11, 1, 0), T(2026, 11, 1, 6)); // 01:00 happens twice: 7 real hours
  eq(sm(fall), [[-1, 5, 1], [0, 7, 2.5], [-1, 5, 3.5]], 'repeated hour: both 1:00 hours and the half hour after are the period');
  eq(fall.reduce((a, x) => a + (x.toMs - x.fromMs), 0) / 3600000, 7, 'repeated hour: the day to 6 AM is 7 real hours');
  assert(new Date(2026, 2, 8, 12).getTimezoneOffset() === 420, 'the fixture really runs in America/Los_Angeles');
}

// ---- docs example: SDG&E TOU-DR1 ----
const doc = fs.readFileSync(require('path').join(__dirname, '..', '..', '..', '..', 'docs', 'ENERGY_RATES.md'), 'utf8');
const ex = doc.match(/## Example: SDG&E TOU-DR1[\s\S]*?```\r?\n(\{[\s\S]*?\})\r?\n```/);
assert(!!ex, 'docs/ENERGY_RATES.md holds the TOU-DR1 example JSON');
if (ex) {
  const loaded = sb.rtFromJson(JSON.parse(ex[1]));
  assert(loaded.ok, 'the example loads as is (' + (loaded.err || 'ok') + ')');
  if (loaded.ok) {
    eq(loaded.model.note, 'SDG&E TOU-DR1 2026-08', 'the example note names the plan and the month');
    const w = loaded.model;
    const pr = (y, mo, d, h) => at(w, new Date(y, mo - 1, d, h)).price;
    eq(pr(2026, 7, 11, 13), 3743, 'summer Saturday 1 PM: super off-peak');
    eq(pr(2026, 12, 12, 13), 4372, 'winter Saturday 1 PM: super off-peak');
    eq(pr(2026, 7, 11, 17), 6914, 'summer Saturday 5 PM: on-peak');
    eq(pr(2026, 12, 12, 17), 6147, 'winter Saturday 5 PM: on-peak');
    eq(pr(2026, 3, 10, 11), 4372, 'Tuesday 11 AM in March: weekday super off-peak');
    eq(pr(2026, 7, 7, 11), 4642, 'Tuesday 11 AM in July: summer off-peak');
    eq(pr(2026, 12, 8, 11), 5306, 'Tuesday 11 AM in December: winter off-peak');
    eq(pr(2026, 7, 7, 5), 3743, 'Tuesday 5 AM in July: summer super off-peak');
    eq(pr(2026, 12, 8, 5), 4372, 'Tuesday 5 AM in December: winter super off-peak');
    eq(pr(2026, 7, 12, 23), 4642, 'Sunday 11 PM in July: summer off-peak');
    eq(pr(2026, 12, 13, 23), 5306, 'Sunday 11 PM in December: winter off-peak');
    eq(w.default_price, 0, 'the default stays unset: the last two rows cover every minute');
  }
}

console.log(`\n${passed} passed, ${failed} failed`);
process.exit(failed ? 1 : 0);
