/* COOLING (owner 2026-12-26): the banner over the graph and the whole-firing bar of main_page.html. Extracts the real COOLING_UI block (between its two
 * marker lines) and runs it in a vm with app.js's real kcDur / kcDoneAround / kcUnit, so a mutation of the page logic fails here.
 * Run: node test_cooling_ui.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { loadKcDur } = require('./_kcdur_loader.js');
const { loadKcUnit } = require('./_kcunit_loader.js');

const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8').replace(/\r\n/g, '\n');
const m = SRC.match(/\/\/ COOLING_UI_BEGIN\n([\s\S]*?)\n\/\/ COOLING_UI_END/);
if (!m) throw new Error('COOLING_UI block not found');
let failed = 0;
function assert(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
const eq = (a, b, l) => assert(a === b, l + ' (got ' + JSON.stringify(a) + ')');

function load(unit) {
  const els = {};
  const mk = (id) => (els[id] = els[id] || { id, hidden: false, textContent: '', innerHTML: '', style: {}, querySelector(sel) { return els[sel] = els[sel] || { style: {}, innerHTML: '' }; } });
  const win = {};
  loadKcDur(win);
  win.kcUnit = loadKcUnit(unit);
  win.kcEscapeHtml = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/"/g, '&quot;');
  const calls = [];
  const ctx = { window: win, document: { getElementById: mk }, Date, Math, isFinite, Array, Number, fetch: () => Promise.resolve({ text: () => Promise.resolve('') }),
    lastExecStatus: null, lastAutotuneStatus: null, renderProgress: (st) => calls.push(st), currentChartView: () => 'idle', parseHistoryCsv: () => [] };
  vm.createContext(ctx);
  vm.runInContext(m[1] + '\nthis.api = { coolBannerText, coolTblAt, coolRoundS, coolBarModel, coolBarRemainingText, coolRenderBar, renderCoolBanner, coolPastSegs, coolAheadSegs, coolRunsSegs, coolNowText, coolHeldReset };', ctx);
  ctx.els = els; ctx.calls = calls;
  return ctx;
}
const at = (y, mo, d, h, mi) => new Date(y, mo - 1, d, h, mi, 0).getTime();
const TBL = [30000, 36000, 40000, 43000, 46000];
const cool = (o) => Object.assign({ state: 2, rate_c_h: 58.0, eta_s: 22800, hot_c: 330, safe_c: 93.3, src: 2, tbl_s: TBL }, o || {});

// ---- banner text
{
  const F = load('f').api;
  const NOW = at(2026, 12, 26, 10, 0);
  eq(F.coolBannerText(cool(), NOW), 'Cooling: 104 F per hour. Hottest zone now 626 F. Should be below 200 F in about 6 h 20 min, around 4:20 PM.', 'banner: rate, hottest zone, duration and clock time in F');
  eq(F.coolBannerText(cool({ eta_s: 52800 }), NOW), 'Cooling: 104 F per hour. Hottest zone now 626 F. Should be below 200 F in about 14 h 40 min, around Sun 12:40 AM.', 'banner: weekday added when the time is not today');
  eq(F.coolBannerText(cool({ state: 1, rate_c_h: null, eta_s: null }), NOW), 'Cooling. The time estimate appears in a few minutes.', 'banner: first minutes');
  eq(F.coolBannerText(cool({ rate_c_h: null, eta_s: null }), NOW), 'Cooling. The time estimate appears in a few minutes.', 'banner: state 2 without a time falls back to the first-minutes sentence');
  eq(F.coolBannerText(cool({ state: 3, hot_c: 90.6, rate_c_h: null, eta_s: null }), NOW), 'The kiln reads 195 F, below your safe opening temperature of 200 F.', 'banner: below the limit (a statement about the reading, never "safe")');
  eq(F.coolBannerText(cool({ state: 0, rate_c_h: null, eta_s: null }), NOW), '', 'banner: nothing on a cold idle kiln after a restart');
  eq(F.coolBannerText(undefined, NOW), '', 'banner: no cooling object (older firmware) is nothing');
  const C = load('c').api;
  eq(C.coolBannerText(cool(), NOW), 'Cooling: 58 C per hour. Hottest zone now 330 C. Should be below 93 C in about 6 h 20 min, around 4:20 PM.', 'banner: the selected unit C');
  eq(C.coolBannerText(cool({ state: 3, hot_c: 90.6 }), NOW), 'The kiln reads 91 C, below your safe opening temperature of 93 C.', 'safe text in C');
  // L2: state 3 is held up to 2 C above the limit: at or above the limit the sentence says "about", never "below"
  eq(F.coolBannerText(cool({ state: 3, hot_c: 95.0, rate_c_h: null, eta_s: null }), NOW), 'The kiln reads 203 F, about your safe opening temperature of 200 F.', 'L2: state 3 held above the limit (203 F): "about", not "below"');
  eq(F.coolBannerText(cool({ state: 3, hot_c: 93.3, rate_c_h: null, eta_s: null }), NOW), 'The kiln reads 200 F, about your safe opening temperature of 200 F.', 'L2: exactly at the limit: "about"');
  eq(C.coolBannerText(cool({ state: 3, hot_c: 94.5 }), NOW), 'The kiln reads 95 C, about your safe opening temperature of 93 C.', 'L2: in C');
  eq(C.coolBannerText(cool({ state: 3, hot_c: 93.0 }), NOW), 'The kiln reads 93 C, about your safe opening temperature of 93 C.', 'L2: just under the limit but the shown figures are equal (93 and 93): "about", never "93 C, below 93 C"');
  eq(C.coolBannerText(cool({ state: 3, hot_c: 92.4 }), NOW), 'The kiln reads 92 C, below your safe opening temperature of 93 C.', 'L2: shown figures differ (92 < 93): "below"');
  eq(F.coolBannerText(cool({ state: 3, hot_c: 93.2, rate_c_h: null, eta_s: null }), NOW), 'The kiln reads 200 F, about your safe opening temperature of 200 F.', 'L2: 93.2 C = 199.8 F shows 200, equal to the limit (200 F): "about"');
  const G = load('f').api;
  eq(G.coolBannerText(cool({ safe_c: 120 }), NOW).indexOf('below 248 F') > 0, true, 'a changed safe temperature is shown in the sentence (120 C = 248 F)');
}
// ---- banner DOM: also logged out (no session role needed), hidden while a firing runs
{
  const c = load('f');
  c.api.renderCoolBanner({ cooling: cool() }, { state: 'done' });
  assert(c.els.coolBanner.hidden === false && /Cooling: 104 F per hour/.test(c.els.coolBanner.innerHTML) && /Always check yourself before opening the lid\./.test(c.els.coolBanner.innerHTML), 'banner shown from the status document alone');
  c.api.renderCoolBanner({ cooling: cool() }, { state: 'running' });
  assert(c.els.coolBanner.hidden === true && c.els.coolBanner.textContent === '', 'banner hidden while a firing runs');
  c.api.renderCoolBanner({ cooling: cool({ state: 0 }) }, { state: 'idle' });
  assert(c.els.coolBanner.hidden === true, 'banner hidden on state 0');
  c.api.renderCoolBanner({}, null);
  assert(c.els.coolBanner.hidden === true, 'banner hidden without a cooling object');
}
// ---- table interpolation and rounding
{
  const a = load('c').api;
  eq(Math.round(a.coolTblAt(cool(), 500)), 30000, 'table at the 500 C peak');
  eq(Math.round(a.coolTblAt(cool(), 900)), 40000, 'table at 900 C');
  const mid = a.coolTblAt(cool(), 800);
  assert(mid > 36000 && mid < 40000, 'between table points is between the figures');
  eq(a.coolTblAt(cool(), 50), 0, 'below safe is 0');
  const lo = a.coolTblAt(cool(), 300);
  assert(lo > 0 && lo < 30000, 'below the lowest peak it shortens (log shape), not linear to zero');
  eq(a.coolTblAt(cool({ tbl_s: undefined }), 900), null, 'no table: null');
  eq(a.coolRoundS(20), 60, 'round: min 1 min');
  eq(a.coolRoundS(3600 * 9 + 200), 3600 * 9 + 600 * 0 + 0, 'round: hours to 10 min');
}
// ---- bar: mid ramp
const rows = (pairs) => pairs.map(([t, target]) => ({ t, target, zoneActual: [target - 20] }));
const ramp = [];
for (let t = 0; t <= 7200; t += 30) ramp.push([t, 20 + t / 3600 * 100]); // 100 C/h for 2 h
{
  const a = load('c').api;
  const st = { state: 'running', elapsed_s: 7200, remaining_s: 7200 + 3600, remaining_is_estimate: true, total_planned_s: 18000,
    plan_ahead: [[0, 220], [7200, 1000], [10800, 1000]] }; // a 7200 s ramp then a 3600 s hold
  const mdl = a.coolBarModel(st, rows(ramp), cool({ state: 0 }), false);
  const kinds = mdl.segs.map((s) => s.k).join(',');
  eq(kinds, 'heat,hold,cool', 'mid ramp: heating (past and future joined), hold, estimated cooling');
  eq(Math.round(mdl.segs[0].s), 14400, 'heating length = 2 h done + 2 h planned');
  eq(mdl.segs[0].done > 0 && mdl.segs[0].done < mdl.segs[0].s, true, 'done part inside the heating segment');
  assert(mdl.coolS > 0 && mdl.coolEst === true, 'cooling length present, flagged an estimate');
  eq(mdl.segs[mdl.segs.length - 1].k, 'cool', 'cooling is the last part');
  const sum = mdl.segs.reduce((x, s) => x + s.s, 0);
  assert(Math.abs(sum - mdl.total) < 1e-6, 'total = sum of parts');
  assert(Math.abs(mdl.total - (7200 + st.remaining_s + mdl.coolS)) < 1, 'bar total agrees with elapsed + remaining + cooling');
  const txt = a.coolBarRemainingText(st, mdl, cool({ state: 0 }), at(2026, 12, 26, 8, 0));
  assert(/^3 h left, done around 11:00 AM, then about \d+ h( \d+ min)? cooling$/.test(txt), 'remaining text: left, then about N cooling (got ' + txt + ')');
  eq(Math.round(mdl.marker), 7200, 'marker at now');
}
// ---- bar: in a hold; ramp lock makes the firing late (past longer than planned, future follows the live plan)
{
  const a = load('c').api;
  const pts = [];
  for (let t = 0; t <= 3600; t += 30) pts.push([t, 20 + t / 3600 * 480]);
  for (let t = 3630; t <= 7200; t += 30) pts.push([t, 500]);
  const st = { state: 'running', elapsed_s: 7200, remaining_s: 1800, remaining_is_estimate: true, total_planned_s: 9000, plan_ahead: [[0, 500], [1800, 500]] };
  const mdl = a.coolBarModel(st, rows(pts), cool({ state: 0 }), false);
  eq(mdl.segs.map((s) => s.k).join(','), 'heat,hold,cool', 'in a hold: heat, hold, estimated cooling');
  eq(Math.round(mdl.segs[1].s), 3600 + 1800, 'hold = past 1 h + 30 min still to come');
  // late: the commanded setpoint held back by ramp lock shows as a longer recorded stretch, the future is the live plan
  const st2 = Object.assign({}, st, { elapsed_s: 9000, remaining_s: 1800 });
  const late = rows(pts.concat([[9000, 500]]));
  const mdl2 = a.coolBarModel(st2, late, cool({ state: 0 }), false);
  assert(Math.abs(mdl2.total - (9000 + 1800 + mdl2.coolS)) < 1 && Math.round(mdl2.marker) === 9000, 'late firing: lengths and marker follow elapsed + remaining');
}
// ---- L3: an autotune with the executor idle: the executor's run list is the previous firing's and is not drawn
{
  const ctx = load('c'), a = ctx.api;
  const st = { state: 'idle', elapsed_s: 0, runs: [0, 30000, 1, 6000] };
  const pts = [];
  for (let t = 0; t <= 3600; t += 30) pts.push([t, 100]);
  ctx.wgAtActive = () => false;
  const m0 = a.coolBarModel(st, rows(pts), cool({ state: 2 }), false);
  assert(m0 && m0.segs.some((s) => s.s >= 29999), 'L3: no autotune: the stopped firing is drawn from its run list (500 min heat)');
  ctx.wgAtActive = () => true;
  const m1 = a.coolBarModel(st, rows(pts), cool({ state: 2 }), false);
  assert(!m1 || !m1.segs.some((s) => s.s >= 29999), 'L3: an autotune is active with the executor idle: the previous firing\'s run list is not drawn');
}
// ---- L3 (follow-up): after a single-zone autotune (the engine, not the executor) st.runs is still the previous firing's: the whole-firing log decides
{
  // a run of `runS` seconds: a climb to 300 C in the first half, a hold in the second (phase ph), then 30 min of cooling rows (phase 4, no setpoint)
  const logRows = (runS, ph, withPhase) => {
    const r = [];
    for (let t = 0; t <= runS; t += 30) r.push({ t, target: t < runS / 2 ? 20 + 280 * t / (runS / 2) : 300, zoneActual: [t < runS / 2 ? 20 + 280 * t / (runS / 2) - 5 : 295], phase: withPhase ? ph : undefined });
    for (let t = runS + 30; t <= runS + 1800; t += 30) r.push({ t, target: NaN, zoneActual: [295 - (t - runS) * 0.05], phase: withPhase ? 4 : undefined });
    return r;
  };
  const ctx = load('c'), a = ctx.api; ctx.wgAtActive = () => false;
  const old = [0, 30000, 1, 6000]; // the previous firing: 500 min heating, 100 min hold
  const idle = (o) => Object.assign({ state: 'idle', elapsed_s: 0, total_planned_s: null, remaining_s: null, remaining_is_estimate: false, runs: old }, o || {});
  const cl = cool({ state: 2 });
  const big = (m) => !!m && m.segs.some((x) => x.s >= 29999);
  const kinds = (m) => m.segs.map((x) => x.k).join(',');
  let m = a.coolBarModel(idle({ last_run: { present: true, profile_id: 3 } }), logRows(3600, 2, true), cl, false);
  assert(m && !big(m) && /heat/.test(kinds(m)) && /hold/.test(kinds(m)) && /cool$/.test(kinds(m)), 'L3 after a single-zone autotune (last_run is the firing): the old list is not drawn, the bar comes from the rows: heat, hold, cool (got ' + (m && kinds(m)) + ')');
  m = a.coolBarModel(idle({ last_run: { present: false } }), logRows(3600, 2, true), cl, false);
  assert(m && !big(m), 'L3 same, record acknowledged (no last_run): the old list is longer than the log: not drawn');
  m = a.coolBarModel(idle({ runs: [0, 1200] }), logRows(3600, 2, true), cl, false);
  assert(m && !(m.segs[0].k === 'heat' && Math.abs(m.segs[0].s - 1200) < 1), 'L3 same, an older SHORT list (20 min) against a 60 min autotune log: not drawn either');
  m = a.coolBarModel(idle({ runs: [0, 1800, 1, 1800], last_run: { present: true, profile_id: 255 } }), logRows(3600, 2, true), cl, false);
  assert(m && m.segs[0].k === 'heat' && Math.abs(m.segs[0].s - 1800) < 1, 'L3 an all-zones autotune (an executor run, profile 255): its own list is kept');
  m = a.coolBarModel(idle({ runs: [0, 900, 1, 2700], last_run: { present: true, profile_id: 3 } }), logRows(3600, 2, true), cl, false);
  assert(m && m.segs[0].k === 'heat' && Math.abs(m.segs[0].s - 900) > 100, 'L3 an older 60 min firing list of the SAME length as the autotune log, last_run names the firing: not drawn');
  m = a.coolBarModel(idle({ runs: [0, 1500, 1, 1500], last_run: { present: true, profile_id: 255 } }), logRows(3600, 2, true), cl, false);
  assert(m && m.segs[0].k === 'heat' && Math.abs(m.segs[0].s - 1500) < 1, 'L3 an all-zones autotune with a pause (list shorter than the log): last_run 255 keeps the list');
  m = a.coolBarModel(idle({ runs: [0, 1800, 1, 1800] }), logRows(3600, 2, true), cl, false);
  assert(m && m.segs[0].k === 'heat' && Math.abs(m.segs[0].s - 1800) < 1, 'L3 an all-zones autotune without a last_run record: the list that matches the log length is kept');
  m = a.coolBarModel(idle({ runs: [0, 1800, 1, 1800] }), logRows(3600, 1, true), cl, false);
  assert(m && m.segs[0].k === 'heat' && Math.abs(m.segs[0].s - 1800) < 1, 'L3 a firing after an autotune: its list is used');
  m = a.coolBarModel(idle({ runs: [0, 1800, 1, 1200] }), logRows(3600, 1, true), cl, false);
  assert(m && m.segs[0].k === 'heat' && Math.abs(m.segs[0].s - 1800) < 1, 'L3 a firing with a 10 min pause (pauses are in the log, not in the list): its list is used');
  m = a.coolBarModel(idle(), logRows(3600, 1, true).map((r) => Object.assign({}, r)), cl, false);
  assert(!m || !big(m), 'L3 a log shorter than the list (an older run): not drawn');
  m = a.coolBarModel(idle({ runs: [0, 1800, 1, 1800] }), logRows(3600, 0, false), cl, false);
  assert(m && m.segs[0].k === 'heat' && Math.abs(m.segs[0].s - 1800) < 1, 'L3 older firmware (ring rows without a phase): the list is used as before');
  eq(a.coolBarModel(idle(), [], cl, false), null, 'L3 a page reloaded in the cooling, the log not yet read: no old bar meanwhile');
}
// ---- bar: unknown length ahead keeps the plain bar; autotune counts as a hold
{
  const a = load('c').api;
  eq(a.coolBarModel({ state: 'running', elapsed_s: 100, remaining_s: null, plan_ahead: null }, [], cool(), false), null, 'unknown remaining: no whole bar');
  const mdl = a.coolBarModel({ state: 'running', elapsed_s: 3600, remaining_s: 7200, plan_ahead: null }, rows(ramp.slice(0, 120)), cool({ state: 0 }), true);
  eq(mdl.segs.filter((s) => s.k === 'hold').length, 1, 'all-zones autotune: the rest is a hold');
  const mdl2 = a.coolBarModel({ state: 'running', elapsed_s: 3600, remaining_s: 7200, plan_ahead: null }, [], cool({ state: 0 }), false);
  eq(mdl2.segs[mdl2.segs.length - 2].k, 'unk', 'old firmware without plan_ahead: neutral colour, not a guessed type');
}
// ---- bar: cooling, safe, stopped
{
  const a = load('c').api;
  const all = ramp.concat([[7230, 1000]]); // run ended at 1000 C
  const rr = rows(all); rr[rr.length - 1].zoneActual = [1000];
  const done = { state: 'done', elapsed_s: 7230, remaining_s: 0, remaining_is_estimate: false, total_planned_s: 7230, plan_ahead: null };
  const m1 = a.coolBarModel(done, rr, cool({ state: 2, eta_s: 20000 }), false);
  const last = m1.segs[m1.segs.length - 1];
  eq(last.k, 'cool', 'cooling: blue part last');
  assert(last.done > 0 && last.done < last.s && Math.abs((last.s - last.done) - 20000) < 1, 'cooling: marker sits eta from the end of the blue part');
  assert(Math.abs(m1.marker - (7230 + last.done)) < 1, 'cooling: marker moves through the blue part');
  assert(/^about 5 h 30 min of cooling left$/.test(a.coolBarRemainingText(done, m1, cool({ state: 2, eta_s: 20000 }), 0)), 'cooling: remaining text');
  const m0 = a.coolBarModel(done, rr, cool({ state: 1, rate_c_h: null, eta_s: null }), false);
  assert(m0.segs[m0.segs.length - 1].done >= 0 && m0.segs[m0.segs.length - 1].est === true, 'first minutes: blue part estimated, marker placed from the hottest reading');
  const ms = a.coolBarModel(done, rr, cool({ state: 3, rate_c_h: null, eta_s: null }), false);
  const ls = ms.segs[ms.segs.length - 1];
  assert(ls.done === ls.s && Math.abs(ms.marker - ms.total) < 1e-6, 'safe: blue part full, marker at the end');
  eq(a.coolBarRemainingText(done, ms, cool({ state: 3 }), 0), 'cooled to 330 C', 'cooled: text names the reading, not "safe"');
  // the estimate was too short: the blue part grows to the live eta
  const mg = a.coolBarModel(done, rr, cool({ state: 2, eta_s: 90000 }), false);
  assert(mg.segs[mg.segs.length - 1].s >= 90000, 'blue part grows when the live time is longer than the table');
  // a stopped run (idle) still cooling: bar shows what was done, then blue
  const idle = { state: 'idle', elapsed_s: 0, remaining_s: null, plan_ahead: null };
  const mi = a.coolBarModel(idle, rr, cool({ state: 2, eta_s: 20000 }), false);
  assert(mi && mi.segs[mi.segs.length - 1].k === 'cool' && Math.round(mi.segs[0].s) > 0, 'stopped run: past part then blue');
  eq(a.coolBarModel(idle, rr, cool({ state: 0 }), false), null, 'idle and no cooling: no bar');
  eq(a.coolBarModel(idle, [], cool({ state: 2 }), false), null, 'idle cooling without a recorded run: no bar');
  const flt = { state: 'faulted', elapsed_s: 7230, remaining_s: null, plan_ahead: null, total_planned_s: 20000 };
  const mf = a.coolBarModel(flt, rr, cool({ state: 2, eta_s: 20000 }), false);
  assert(mf && mf.segs.every((s) => s.k !== 'unk') && mf.segs[mf.segs.length - 1].k === 'cool', 'faulted: what was done, then blue (not the stale plan total)');
}
// ---- render: widths by planned time, solid and pale, marker
{
  const c = load('c');
  const track = { innerHTML: '' }, marker = { style: {} };
  const wrap = { querySelector: (s) => (s === '.cool-track' ? track : marker) };
  const mdl = { segs: [{ k: 'heat', s: 3000, done: 3000, est: false }, { k: 'hold', s: 1000, done: 0, est: true }, { k: 'cool', s: 6000, done: 0, est: true }], total: 10000, marker: 3000 };
  c.api.coolRenderBar(mdl, wrap);
  assert(/cb-heat" style="flex:3000.0 1 0"[^>]*><i style="width:100.0%"/.test(track.innerHTML), 'heat segment: flex = seconds, fully solid');
  assert(/cb-hold" style="flex:1000.0 1 0"[^>]*><i style="width:0.0%"/.test(track.innerHTML), 'hold segment: pale (0 solid)');
  assert(/cb-cool" style="flex:6000.0 1 0"/.test(track.innerHTML) && /title="Cooling, about 1 h 40 min"/.test(track.innerHTML), 'cooling segment: colour class and a title in words');
  eq(marker.style.left, '30.00%', 'marker position');
}
// ---- the page itself: legend words, colours per kind, no sideways scroll rules
{
  assert(/<div class="cool-legend"><span><i class="cb-heat"><\/i>Heating<\/span><span><i class="cb-hold"><\/i>Hold<\/span><span><i class="cb-cool"><\/i>Cooling<\/span><span class="cool-leg-unk" hidden>/.test(SRC) && /id="coolNow"/.test(SRC), 'legend in words, grey entry hidden by default, Now line present');
  assert(/\.cb-heat i \{ background: var\(--cb-heat\)/.test(SRC) && /--cb-heat: #c62828/.test(SRC) && /--cb-hold: #e8b800/.test(SRC) && /--cb-cool: #1f5fbf/.test(SRC), 'red heating, yellow hold, blue cooling in the light theme');
  assert(/:root\[data-theme="dark"\] \{ --cb-heat/.test(SRC), 'dark theme colours defined');
  assert(/id="coolBanner"/.test(SRC) && SRC.indexOf('id="coolBanner"') < SRC.indexOf('id="historyChart"'), 'banner sits above the graph');
}
// ---- COOLING fix round: every state and sensor value, missing fields, text rules
{
  const NOW = at(2026, 12, 26, 10, 0);
  for (const unit of ['f', 'c']) {
    const a = load(unit).api;
    const u = unit === 'f' ? 'F' : 'C';
    for (const state of [0, 1, 2, 3]) {
      const t = a.coolBannerText(cool({ state, sensor: 0 }), NOW);
      if (state === 0) eq(t, '', unit + ': state 0 sensor 0 has no banner');
      else assert(t.length > 0 && !/not trustworthy|not reading/.test(t), unit + ': state ' + state + ' sensor 0 has a plain banner');
    }
    for (const sensor of [1, 2, 7]) {
      for (const state of [0, 1, 2, 3]) {
        const t = a.coolBannerText(cool({ state, sensor }), NOW);
        assert(/No time estimate is shown\.$/.test(t) && !/check/i.test(t), unit + ': sensor ' + sensor + ' state ' + state + ' ends with the no-time sentence; the banner\'s own last line says check yourself (said once)');
        if (sensor !== 2) assert(/a lid opened early does this too/.test(t), unit + ': sensor ' + sensor + ' state ' + state + ' names the opened lid');
        assert(!/Safe to open|safe to open|below \d+ [FC]\. /.test(t) && !/ in about |around /.test(t), unit + ': sensor ' + sensor + ' state ' + state + ' never says safe and gives no time');
        assert(sensor === 2 ? /thermocouple is not reading/.test(t) : /not trustworthy/.test(t), unit + ': sensor ' + sensor + ' states the doubt');
      }
    }
    assert(a.coolBannerText(cool({ state: 1, sensor: 2, hot_c: 71.2 }), NOW).indexOf('The working sensors read ' + (unit === 'f' ? '160 F' : '71 C')) >= 0, unit + ': a missing sensor names the working sensors\' reading in the selected unit');
    assert(!/The working sensors/.test(a.coolBannerText(cool({ state: 1, sensor: 1, hot_c: 71.2 }), NOW)), unit + ': a reading in doubt names no temperature (nothing false)');
    // missing and null fields: never an error, never a false statement
    eq(a.coolBannerText({}, NOW), '', 'empty cooling object: nothing');
    eq(a.coolBannerText({ state: 2 }, NOW), 'Cooling. The time estimate appears in a few minutes.', 'state 2 without rate and time');
    eq(a.coolBannerText({ state: 2, rate_c_h: 50, eta_s: null }, NOW), 'Cooling. The time estimate appears in a few minutes.', 'null eta');
    eq(a.coolBannerText({ state: 3 }, NOW), 'The kiln reads below your safe opening temperature.', 'state 3 without safe_c');
    assert(!/Hottest zone/.test(a.coolBannerText(cool({ hot_c: null }), NOW)) && /in about 6 h 20 min/.test(a.coolBannerText(cool({ hot_c: null }), NOW)), 'null hot_c: no hottest-zone sentence, the rest stays');
    eq(a.coolBannerText(cool({ sensor: null }), NOW).slice(0, 8), 'Cooling:', 'null sensor is fine');
    eq(a.coolBannerText(cool({ sensor: undefined }), NOW).slice(0, 8), 'Cooling:', 'missing sensor (older firmware) is fine');
    eq(a.coolBannerText('x', NOW) + a.coolBannerText(null, NOW) + a.coolBannerText(5, NOW), '', 'not an object: nothing');
    eq(a.coolBannerText(cool({ state: '3' }), NOW), '', 'a state that is not a number says nothing');
  }
  const c = load('f');
  c.api.renderCoolBanner({ cooling: cool({ state: 1, sensor: 1, rate_c_h: null, eta_s: null }) }, { state: 'done' });
  assert(c.els.coolBanner.hidden === false && /cool-warn/.test(c.els.coolBanner.className) && /Always check yourself before opening the lid\./.test(c.els.coolBanner.innerHTML), 'sensor banner: shown, warning class, the check line');
  c.api.renderCoolBanner({ cooling: cool({ state: 3, hot_c: 90.6 }) }, { state: 'done' });
  assert(!/cool-warn/.test(c.els.coolBanner.className) && /The kiln reads 195 F, below your safe opening temperature of 200 F\./.test(c.els.coolBanner.innerHTML) && !/Safe to open/i.test(c.els.coolBanner.innerHTML) && /Always check yourself/.test(c.els.coolBanner.innerHTML), 'safe banner keeps the check line');
  c.api.renderCoolBanner({ cooling: cool({ state: 1, sensor: 2 }) }, { state: 'running' });
  assert(c.els.coolBanner.hidden === true, 'hidden while a firing runs, also with a sensor flag');
}
// ---- the bar from the executor's run list
const R = (...p) => p;
{
  const a = load('c').api;
  eq(JSON.stringify(a.coolRunsSegs([0, 5400, 1, 3600, 2, 900])), '[{"k":"heat","s":5400},{"k":"hold","s":3600},{"k":"cool","s":900}]', 'runs: kinds 0,1,2 map to heat, hold, cool');
  eq(a.coolRunsSegs([3, 100])[0].k, 'unk', 'runs: kind 3 is unknown');
  eq(a.coolRunsSegs([]) + '|' + a.coolRunsSegs(undefined) + '|' + a.coolRunsSegs(null) + '|' + a.coolRunsSegs([0]) + '|' + a.coolRunsSegs([9, 5]) + '|' + a.coolRunsSegs([0, -5]) + '|' + a.coolRunsSegs(['0', 5]), 'null|null|null|null|null|null|null', 'runs: empty, missing, odd, bad kind, negative, strings are refused');
  const st = { state: 'running', elapsed_s: 16200, remaining_s: 3600, remaining_is_estimate: true, total_planned_s: 19800, runs: [0, 5400, 1, 3600, 0, 7200], plan_ahead: [[0, 900], [3600, 900]] };
  const m1 = a.coolBarModel(st, [], cool({ state: 0 }), false);
  eq(m1.segs.map((s) => s.k).join(','), 'heat,hold,heat,hold,cool', 'runs drawing: what really happened, then the plan, then the cooling');
  assert(!m1.segs.some((s) => s.k === 'unk'), 'runs drawing: no grey part when the list exists, even with no history rows');
  eq(Math.round(m1.pastS), 16200, 'runs drawing: past = sum of the run list');
  eq(a.coolNowText(st, m1, cool({ state: 0 })), 'Now: heating', 'Now text from the last run kind');
  const stH = Object.assign({}, st, { runs: [0, 5400, 1, 3600] });
  eq(a.coolNowText(stH, a.coolBarModel(stH, [], cool({ state: 0 }), false), cool({ state: 0 })), 'Now: hold', 'Now: hold');
  // kind 3: grey and only then
  const st3 = Object.assign({}, st, { runs: [3, 600, 0, 4800, 1, 10800] });
  const m3 = a.coolBarModel(st3, [], cool({ state: 0 }), false);
  eq(m3.segs[0].k, 'unk', 'a warm start: the unknown part is grey');
  const track = { innerHTML: '' }, marker = { style: {} }, leg = { hidden: true };
  a.coolRenderBar(m3, { querySelector: (s) => (s === '.cool-track' ? track : s === '.cool-leg-unk' ? leg : marker) });
  eq(leg.hidden, false, 'legend entry for the grey part appears when present');
  a.coolRenderBar(m1, { querySelector: (s) => (s === '.cool-track' ? track : s === '.cool-leg-unk' ? leg : marker) });
  eq(leg.hidden, true, 'legend entry for the grey part is hidden when no grey part');
  // malformed list falls back to the rows, no error
  const bad = a.coolBarModel(Object.assign({}, st, { runs: [0, 'x'] }), rows(ramp), cool({ state: 0 }), false);
  assert(bad && bad.segs.length > 0, 'malformed runs: falls back to history rows without an error');
  const none = a.coolBarModel(Object.assign({}, st, { runs: undefined }), rows(ramp), cool(), false);
  assert(none && none.segs.length > 0, 'older firmware without runs: still drawn');
}
// ---- pause (M6): the bar neither grows nor shifts
{
  const a = load('c').api;
  const run = { state: 'running', elapsed_s: 7200, remaining_s: 3600, remaining_is_estimate: false, total_planned_s: 10800, runs: [0, 3600, 1, 3600], plan_ahead: [[0, 500], [3600, 500]] };
  const paused = Object.assign({}, run, { state: 'paused' });
  const m1 = a.coolBarModel(run, [], cool({ state: 0 }), false);
  const m2 = a.coolBarModel(paused, [], cool({ state: 0 }), false);
  eq(Math.round(m2.pastS) + '/' + Math.round(m2.total), Math.round(m1.pastS) + '/' + Math.round(m1.total), 'pause with runs: past and total unchanged');
  assert(/^Now: paused \(hold\)$/.test(a.coolNowText(paused, m2, cool({ state: 0 }))), 'Now: paused (hold)');
  // fallback without runs: a one hour pause inside the wall-clock history rows
  const pts = [];
  for (let t = 0; t <= 3600; t += 30) pts.push([t, 20 + t / 3600 * 480]);
  for (let t = 3630; t <= 10800; t += 30) pts.push([t, 500]); // hold, wall time 3 h; the last hour was a pause
  const b = load('c').api;
  const m = b.coolBarModel({ state: 'paused', elapsed_s: 7200, remaining_s: 1800, plan_ahead: [[0, 500], [1800, 500]] }, rows(pts), cool({ state: 0 }), false);
  eq(Math.round(m.pastS), 7200, 'fallback: the past part is elapsed_s, not wall time');
  eq(m.segs.map((s) => s.k).join(','), 'heat,hold,cool', 'fallback: a 1 h ramp, then the hold (no 2 h hold from the pause)');
  assert(m.segs[0].s < 3600 && m.segs[0].s > 2000, 'fallback: the pause is taken out of the recorded time, not added to the ramp');
}
// ---- the mark never goes back (M2) and a new start resets it
{
  const a = load('c').api;
  const all = ramp.concat([[7230, 1000]]); const rr = rows(all); rr[rr.length - 1].zoneActual = [1000];
  const done = { state: 'done', elapsed_s: 7230, remaining_s: 0, remaining_is_estimate: false, total_planned_s: 7230, plan_ahead: null, runs: [0, 7230] };
  const frac = (m) => m.marker / m.total;
  const seq = [cool({ state: 2, eta_s: 20000 }), cool({ state: 1, rate_c_h: null, eta_s: null, hot_c: 0 }), cool({ state: 0, rate_c_h: null, eta_s: null, hot_c: 0 }),
    cool({ state: 2, eta_s: 60000 }), cool({ state: 0, rate_c_h: null, eta_s: null, hot_c: 600 })];
  let prev = -1, ok = true, last = null;
  seq.forEach((c) => { const m = a.coolBarModel(done, rr, c, false); if (frac(m) < prev - 1e-9) ok = false; prev = frac(m); last = m; });
  assert(ok, 'marker fraction never decreases through states 2, 1, 0, a longer estimate and a hot reading');
  const m12h = a.coolBarModel(done, rr, cool({ state: 0, rate_c_h: null, eta_s: null, hot_c: 25 }), false);
  assert(frac(m12h) > 0.999, 'a long-cooled kiln in state 0 (reading below the limit): bar full, not 54 percent');
  const sens = a.coolBarModel(done, rr, cool({ state: 1, sensor: 1, rate_c_h: null, eta_s: null, hot_c: 25 }), false);
  assert(frac(sens) >= frac(m12h) - 1e-9, 'a sensor in doubt does not move the mark back (and its low reading does not push it forward)');
  const b = load('c').api;
  const s1 = b.coolBarModel(done, rr, cool({ state: 1, sensor: 1, rate_c_h: null, eta_s: null, hot_c: 25 }), false);
  assert(frac(s1) < 0.5, 'sensor in doubt: the reading is not used to move the mark');
  eq(b.coolBarRemainingText(done, s1, cool({ state: 1, sensor: 1 }), 0), 'cooling time unknown: check the temperature yourself', 'sensor in doubt: no time under the bar');
  assert(/in doubt/.test(b.coolNowText(done, s1, cool({ sensor: 1, state: 1 }))) && /not reading/.test(b.coolNowText(done, s1, cool({ sensor: 2, state: 1 }))), 'Now text for a doubtful and a missing sensor');
  // before the history rows have arrived the bar is provisional and must not pin the mark at the end
  const c0 = load('c').api;
  const early = c0.coolBarModel(done, [], cool({ state: 1, sensor: 1, rate_c_h: null, eta_s: null, hot_c: 25 }), false);
  const later = c0.coolBarModel(done, rr, cool({ state: 1, sensor: 1, rate_c_h: null, eta_s: null, hot_c: 25 }), false);
  assert(later.marker / later.total < 0.7, 'a first render without rows does not pin the mark at the end (' + (later.marker / later.total).toFixed(2) + ')');
  // a new start resets the mark
  const run = { state: 'running', elapsed_s: 600, remaining_s: 7200, remaining_is_estimate: true, total_planned_s: 7800, runs: [0, 600], plan_ahead: [[0, 700], [7200, 1000]] };
  const mr = a.coolBarModel(run, rows(ramp.slice(0, 20)), cool({ state: 0 }), false);
  assert(frac(mr) < 0.2, 'a new start: the mark is back at the beginning');
  const run2 = Object.assign({}, run, { elapsed_s: 1200, runs: [0, 1200], remaining_s: 6600 });
  const mr2 = a.coolBarModel(run2, rows(ramp.slice(0, 40)), cool({ state: 0 }), false);
  assert(frac(mr2) >= frac(mr) - 1e-9, 'during a run the mark does not go back either');
}
// ---- autotune (M3)
{
  const a = load('c').api;
  const st = { state: 'running', profile_id: 255, elapsed_s: 3600, remaining_s: 18000, remaining_is_estimate: true, total_planned_s: 21600, plan_ahead: null, runs: [0, 3600], at_test_c: 800 };
  const climb = []; for (let t = 0; t <= 3600; t += 30) climb.push([t, 20 + t / 3600 * 300]); // 300 C per hour so far
  const m = a.coolBarModel(st, rows(climb), cool({ state: 0 }), true);
  eq(m.segs.map((s) => s.k).join(','), 'heat,hold,cool', 'autotune: the climb is red, the test and relay part a hold, then cooling');
  assert(Math.abs(m.coolS - a.coolTblAt(cool(), 800)) < 1, 'autotune: cooling length from the test temperature, not the present setpoint');
  const climbEnd = m.segs[0].s - 3600; // remaining climb: (800 - 300 - 20) C / (300 C/h) ~ 1.6 h
  assert(climbEnd > 5000 && climbEnd < 6500, 'autotune: the rest of the climb is estimated from the recent rise (' + Math.round(climbEnd) + ' s)');
  const nt = a.coolBarModel(Object.assign({}, st, { at_test_c: null }), rows(climb), cool({ state: 0 }), true);
  eq(nt.coolS, 0, 'autotune without a test temperature: no cooling part (not a wrong one)');
  const un = a.coolBarModel(Object.assign({}, st, { at_test_c: undefined }), rows(climb), cool({ state: 0 }), true);
  eq(un.coolS, 0, 'older firmware without at_test_c: no cooling part');
  const hold = a.coolBarModel(Object.assign({}, st, { runs: [0, 3600, 1, 1800], elapsed_s: 5400 }), rows(climb), cool({ state: 0 }), true);
  eq(hold.segs.map((s) => s.k).join(','), 'heat,hold,cool', 'autotune in its hold: the rest is a hold');
  eq(a.coolNowText(st, m, cool({ state: 0 })), 'Now: heating', 'autotune now: heating');
  const end = a.coolBarModel({ state: 'done', profile_id: 255, elapsed_s: 9000, remaining_s: 0, plan_ahead: null, runs: [0, 3600, 1, 5400], at_test_c: 800 }, rows(climb), cool({ state: 2, eta_s: 30000 }), true);
  eq(end.segs[end.segs.length - 1].k, 'cool', 'autotune finished: blue cooling');
}
// ---- slow ramp (L2) in the fallback, and the page's strings
{
  const a = load('c').api;
  const pts = []; for (let t = 0; t <= 14400; t += 30) pts.push([t, 800 - t / 3600 * 8]); // cooling at 8 C per hour
  const s = a.coolPastSegs(rows(pts), 14400);
  eq(s.map((x) => x.k).join(','), 'cool', 'a controlled cooling of 8 C/h is cooling, not a hold');
  const pts2 = []; for (let t = 0; t <= 14400; t += 30) pts2.push([t, 500 + (t % 60 ? 0.1 : 0)]);
  eq(a.coolPastSegs(rows(pts2), 14400).map((x) => x.k).join(','), 'hold', 'noise on a hold stays a hold');
  assert(/--cb-hold: #ffd23f/.test(SRC) && !/#b8860b/.test(SRC), 'dark theme yellow is bright, the old brown is gone');
  assert(/Not recorded/.test(SRC) && /class="cool-now"/.test(SRC), 'legend entry and Now line exist');
}
// ---- bar after the end: the cooling part comes from the whole-firing log (time since the first phase 4 row) plus the time left; the table is the fallback
{
  const a = load('c').api;
  const all = ramp.concat([[7230, 1000]]);
  const rr = rows(all); rr[rr.length - 1].zoneActual = [1000];
  const cr = rr.concat([0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12].map((i) => ({ t: 7230 + i * 300, target: NaN, zoneActual: [1000 - i * 20], phase: 4 })));
  cr[rr.length - 1].phase = 1; // the last firing row
  const done = { state: 'done', elapsed_s: 7230, remaining_s: 0, remaining_is_estimate: false, total_planned_s: 7230, plan_ahead: null };
  a.coolHeldReset();
  const m = a.coolBarModel(done, cr, cool({ state: 2, eta_s: 20000 }), false);
  const last = m.segs[m.segs.length - 1];
  assert(last.k === 'cool' && Math.abs(last.s - 23600) < 1 && Math.abs(last.done - 3600) < 1, 'log: the blue part is the 3600 s already cooled plus the 20000 s left, not the table (got ' + last.s + ' / ' + last.done + ')');
  assert(Math.abs(m.marker - (7230 + 3600)) < 1, 'log: the marker sits at the cooled time');
  a.coolHeldReset();
  const ms = a.coolBarModel(done, cr, cool({ state: 3, rate_c_h: null, eta_s: null }), false);
  const ls = ms.segs[ms.segs.length - 1];
  assert(Math.abs(ls.s - 3600) < 1 && ls.done === ls.s, 'log: safe to open: the blue part is the time it really took');
  a.coolHeldReset();
  const mt = a.coolBarModel(done, rr, cool({ state: 2, eta_s: 20000 }), false);
  const lt = mt.segs[mt.segs.length - 1];
  assert(Math.abs((lt.s - lt.done) - 20000) < 1 && lt.done > 0 && Math.abs(lt.s - 23600) > 1, 'no log: the firmware table stays the basis (got ' + lt.s + ' / ' + lt.done + ')');
  assert(/#progressWrap \{ margin: 0\.6em 0; \}/.test(SRC), 'the bar keeps space under it (text did not touch the card)');
}

// ---- second review: wording, M1 (mark during a run), L3 (grey stub), L4 (the Now line ends)
{
  const F = load('f').api, C = load('c').api;
  const NOW = at(2026, 12, 26, 10, 0);
  eq(F.coolBannerText(cool({ state: 3, hot_c: 90.6, safe_c: 93.3, rate_c_h: null, eta_s: null }), NOW), 'The kiln reads 195 F, below your safe opening temperature of 200 F.', 'state 3: the reading and the setting, no "safe to open"');
  eq(C.coolBannerText(cool({ state: 3, hot_c: 90.6, safe_c: 93.3, rate_c_h: null, eta_s: null }), NOW), 'The kiln reads 91 C, below your safe opening temperature of 93 C.', 'state 3 in C');
  const c1 = load('f');
  c1.api.renderCoolBanner({ cooling: cool({ state: 3, hot_c: 90.6, safe_c: 93.3 }) }, { state: 'done' });
  assert(/The kiln reads 195 F, below your safe opening temperature of 200 F\.<\/div><div class="cool-b-line">Always check yourself before opening the lid\./.test(c1.els.coolBanner.innerHTML), 'state 3 banner ends with the check line');
  const everyText = [];
  for (const state of [0, 1, 2, 3]) for (const sensor of [0, 1, 2]) everyText.push(F.coolBannerText(cool({ state, sensor }), NOW));
  assert(!everyText.some((t) => /safe to open/i.test(t)), 'no banner text in any state says "safe to open"');
  const done = { state: 'done', elapsed_s: 7230, remaining_s: 0, remaining_is_estimate: false, total_planned_s: 7230, plan_ahead: null, runs: [0, 7230] };
  const all = ramp.concat([[7230, 1000]]); const rr = rows(all); rr[rr.length - 1].zoneActual = [1000];
  const cF = load('f').api;
  const md = cF.coolBarModel(done, rr, cool({ state: 3, hot_c: 90.6, safe_c: 93.3 }), false);
  eq(cF.coolNowText(done, md, cool({ state: 3, hot_c: 90.6, safe_c: 93.3 })), 'Now: cooled to 195 F', 'Now line at state 3 names the reading');
  eq(cF.coolBarRemainingText(done, md, cool({ state: 3, hot_c: 90.6, safe_c: 93.3 }), 0), 'cooled to 195 F', 'text under the bar at state 3');
  // L4: more than 12 h after the cooling the firmware is back at state 0 with a last reading below the limit: the line ends
  const m0 = cF.coolBarModel(done, rr, cool({ state: 0, rate_c_h: null, eta_s: null, hot_c: 31, safe_c: 93.3 }), false);
  eq(cF.coolNowText(done, m0, cool({ state: 0, rate_c_h: null, eta_s: null, hot_c: 31, safe_c: 93.3 })), '', 'L4: after the kiln has cooled (12 h on) the "Now: cooling" line is gone');
  eq(cF.coolNowText(done, m0, cool({ state: 0, rate_c_h: null, eta_s: null, hot_c: 600, safe_c: 93.3 })), 'Now: cooling', 'L4: a hot kiln in state 0 (a relay on, a rise) still says cooling');
  // M1: a live edit that lengthens the plan: the mark is the elapsed time, not a held fraction
  const a = load('c').api;
  const rn1 = { state: 'running', elapsed_s: 14400, remaining_s: 3600, remaining_is_estimate: true, total_planned_s: 18000, runs: [0, 14400], plan_ahead: [[0, 900], [3600, 900]] };
  const m1 = a.coolBarModel(rn1, [], cool({ state: 0 }), false);
  const f1 = m1.marker / m1.total;
  const rn2 = Object.assign({}, rn1, { remaining_s: 3600 + 8 * 3600, total_planned_s: 18000 + 8 * 3600, plan_ahead: [[0, 900], [3600, 900], [3600 + 8 * 3600, 900]] });
  const m2 = a.coolBarModel(rn2, [], cool({ state: 0 }), false);
  eq(Math.round(m2.marker), 14400, 'M1: after an edit that adds an 8 h hold the mark is still the elapsed 4 h');
  assert(m2.marker / m2.total < f1 - 0.05, 'M1: the fraction falls with the longer plan (it is not held)');
  eq(a.coolNowText(rn2, m2, cool({ state: 0 })), 'Now: heating', 'M1: and the text says what is happening');
  // after the run has ended the hold applies again, and a new start begins at the elapsed time
  const ended = Object.assign({}, rn2, { state: 'done', remaining_s: 0, elapsed_s: 14400 + 3600 + 8 * 3600, runs: [0, 14400, 1, 3600 + 8 * 3600], plan_ahead: null });
  const me1 = a.coolBarModel(ended, rr, cool({ state: 2, eta_s: 20000 }), false);
  const me2 = a.coolBarModel(ended, rr, cool({ state: 2, eta_s: 60000 }), false);
  assert(me2.marker / me2.total >= me1.marker / me1.total - 1e-9, 'after the end the mark never goes back');
  // L3: a resumed run after a power cut writes [3, 0]: a short grey stub, with the legend entry
  const cut = { state: 'running', elapsed_s: 9000, remaining_s: 3600, remaining_is_estimate: true, total_planned_s: 12600, runs: [0, 5400, 3, 0, 1, 3600], plan_ahead: [[0, 900], [3600, 900]] };
  const rs = a.coolRunsSegs(cut.runs);
  assert(rs && rs.length === 3 && rs[1].k === 'unk' && rs[1].s === 0 && rs[1].stub === true, 'L3: the run list keeps the zero-length "not recorded" entry as a stub');
  const mc = a.coolBarModel(cut, [], cool({ state: 0 }), false);
  eq(mc.segs.map((x) => x.k).join(','), 'heat,unk,hold,cool', 'L3: heat, grey stub, hold, cooling');
  assert(mc.segs[1].stub === true && mc.segs[1].s > 0 && mc.segs[1].s < 0.05 * mc.total, 'L3: the stub has a small visible width');
  assert(mc.realS > 0 && mc.realS < mc.pastS, 'L4: the elapsed time of an ended run excludes the drawn grey stub (realS < pastS)');
  assert(/'Elapsed ' \+ fmtDuration\(st\.state === 'idle' \? model\.realS : st\.elapsed_s\)/.test(SRC), 'L4: the Elapsed text of an ended run uses realS (source scan: renderProgress is outside the extracted block)');
  const track = { innerHTML: '' }, marker = { style: {} }, leg = { hidden: true };
  a.coolRenderBar(mc, { querySelector: (q) => (q === '.cool-track' ? track : q === '.cool-leg-unk' ? leg : marker) });
  eq(leg.hidden, false, 'L3: the legend says "Not recorded" when the stub is present');
  assert(/cb-unk/.test(track.innerHTML) && /Not recorded \(the controller was off or restarted\)/.test(track.innerHTML), 'L3: the stub is grey and its title says why');
  eq(JSON.stringify(a.coolRunsSegs([3, 0])), 'null', 'a list with only a stub is no list');
}

if (failed) { console.log(failed + ' failed'); process.exit(1); }
console.log('all passed');
