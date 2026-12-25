/* Node-only test for the electricity-rates page (docs/ENERGY_RATES.md package r2):
 *   - app.js's kcRatePriceAt (the matching rule, shared with the dashboard cost card),
 *   - rates_page.html's pure form helpers (RATES_FORM block): price conversion, validation, POST body and JSON round trip.
 * Both blocks are extracted VERBATIM from the shipped files.
 * Run: node firmware/KilnFW/App/test/test_rates_page_ui.js     Exit 0 on all-pass, 1 otherwise. */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const read = (f) => fs.readFileSync(resolveDriverFile(DIR, f), 'utf8');

let passed = 0, failed = 0;
function assert(cond, label) {
  if (cond) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); }
}
const eq = (a, b, label) => assert(JSON.stringify(a) === JSON.stringify(b), label + ' (got ' + JSON.stringify(a) + ')');

const win = {};
new Function('window', read('app.js').match(/KCRATE_BEGIN([\s\S]*?)KCRATE_END/)[1])(win);
const at = win.kcRatePriceAt;
const html = read('rates_page.html');
const sb = {};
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
const big = { currency: 'â‚¬', note: 'n'.repeat(40), default_price: 4372, entries: [] };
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

// ---- docs example ----
const doc = fs.readFileSync(require('path').join(__dirname, '..', '..', '..', '..', 'docs', 'ENERGY_RATES.md'), 'utf8');
const ex = doc.match(/## Example: SDG&E TOU-DR1[\s\S]*?```\r?\n(\{[\s\S]*?\})\r?\n```/);
assert(!!ex, 'docs/ENERGY_RATES.md holds the TOU-DR1 example JSON');
if (ex) {
  assert(!sb.rtFromJson(JSON.parse(ex[1])).ok, 'the example is refused while its prices are still TODO');
  const filled = sb.rtFromJson(JSON.parse(ex[1].replace(/"TODO from the bill"/g, '5000')));
  assert(filled.ok, 'the example loads once every price is a number');
  if (filled.ok) {
    const w = { default_price: 0, entries: filled.model.entries };
    eq(at(w, D(2026, 7, 6, 17)).index, 0, 'summer weekday 5 PM is on-peak');
    eq(at(w, D(2026, 12, 6, 17)).index, 1, 'winter Sunday 5 PM is on-peak');
    eq(at(w, D(2026, 3, 9, 11)).index, 6, 'Monday in March 11 AM is super off-peak');
    eq(at(w, D(2026, 7, 9, 11)).index, 7, 'Thursday in July 11 AM is off-peak');
    eq(at(w, D(2026, 7, 11, 13)).index, 4, 'summer Saturday 1 PM is super off-peak');
  }
}

console.log(`\n${passed} passed, ${failed} failed`);
process.exit(failed ? 1 : 0);
