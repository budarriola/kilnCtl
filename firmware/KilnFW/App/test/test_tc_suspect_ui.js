/* Node-only test for decision 70's web UI: the start refusal link (main_page.html startRefusalHref) and the zones page's per-zone
 * "thermocouple suspect" banner (tcSuspectBannerHtml / tcSuspectChecked / renderTcSuspectBanner in zones_page.html).
 * Extracts the real source by marker and runs it in a vm with small stubs (same approach as test_lag_banner.js).
 * Run: node firmware/KilnFW/App/test/test_tc_suspect_ui.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const dir = resolveDriversDir(__dirname);
const ZONES = fs.readFileSync(resolveDriverFile(dir, 'zones_page.html'), 'utf8').split('\n').map((l) => l.replace(/\r$/, ''));
const MAIN = fs.readFileSync(resolveDriverFile(dir, 'main_page.html'), 'utf8').split('\n').map((l) => l.replace(/\r$/, ''));

function fn(lines, name) {
  const s = lines.findIndex((l) => l.indexOf('function ' + name + '(') === 0);
  if (s === -1) throw new Error('function not found: ' + name);
  let e = -1;
  for (let i = s + 1; i < lines.length; i++) if (lines[i] === '}') { e = i; break; }
  if (e === -1) throw new Error('end of ' + name + ' not found');
  return lines.slice(s, e + 1).join('\n');
}

let passed = 0, failed = 0;
function assert(c, label) { if (c) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); } }

const calls = { fetch: [], confirm: [], alert: [], loads: 0 };
let confirmAnswer = true;
let fetchReply = { ok: true };
const els = [];
function mkEl() {
  const e = { className: '', style: {}, children: [], _html: '', attrs: {}, firstChild: null, listeners: {} };
  e.setAttribute = (k, v) => { e.attrs[k] = v; };
  Object.defineProperty(e, 'innerHTML', { get: () => e._html, set: (v) => { e._html = v; } });
  e.querySelector = (sel) => (sel === '.tcchecked' && e._html.indexOf('class="tcchecked"') !== -1)
    ? { addEventListener: (ev, f) => { e.listeners[ev] = f; } } : null;
  els.push(e);
  return e;
}
const ctx = {
  window: {
    kcConfirm: (m) => { calls.confirm.push(m); return Promise.resolve(confirmAnswer); },
    kcAlert: (m) => { calls.alert.push(m); return Promise.resolve(); },
  },
  document: { createElement: mkEl },
  fetch: (url, opts) => { calls.fetch.push({ url, opts }); return Promise.resolve({ status: 200, json: () => Promise.resolve(fetchReply) }); },
  loadCurrent: () => { calls.loads++; },
  current: { tc_suspect: [0, 2, 1] },
  encodeURIComponent, parseInt, String,
};
vm.createContext(ctx);
vm.runInContext([fn(ZONES, 'tcSuspectBannerHtml'), fn(ZONES, 'tcSuspectChecked'), fn(ZONES, 'renderTcSuspectBanner'), fn(MAIN, 'startRefusalHref'), fn(MAIN, 'rideThroughNoteHtml')].join('\n'), ctx);

(async () => {
  const blk = ctx.tcSuspectBannerHtml(2, 1);
  assert(blk.indexOf('Zone 2 thermocouple is suspect') !== -1, 'a blocking zone names the zone (1-based)');
  assert(blk.indexOf('Thermocouple repaired / checked OK') !== -1 && blk.indexOf('class="tcchecked"') !== -1 && blk.indexOf('data-zone="1"') !== -1, 'a blocking zone offers the repaired / checked OK button for that zone');
  assert(/disable the thermocouple/.test(blk) && /blocked/.test(blk), 'the blocking banner explains that disabling is the alternative and the firing is blocked');
  assert(!/\d\s*(&deg;|°|C\b|F\b)/.test(blk.replace(/Zone \d/, '')), 'no temperature in the banner text (units rule: data only from the firmware)');
  const warn = ctx.tcSuspectBannerHtml(1, 2);
  assert(warn.indexOf('Zone 3 thermocouple may read high') !== -1 && /different places/.test(warn), 'a warn zone shows the lenient wording');
  assert(warn.indexOf('tcchecked') === -1 && /does not block/.test(warn), 'a warn zone has no button and says it does not block');
  assert(ctx.tcSuspectBannerHtml(0, 0) === '', 'a clean zone shows nothing');
  assert(ctx.tcSuspectBannerHtml(undefined, 0) === '', 'a missing state shows nothing');

  const zdiv = { children: [], firstChild: null, insertBefore: (n) => { zdiv.children.unshift(n); } };
  ctx.renderTcSuspectBanner(zdiv, 0);
  assert(zdiv.children.length === 0, 'renderTcSuspectBanner adds nothing for a clean zone');
  ctx.renderTcSuspectBanner(zdiv, 1);
  assert(zdiv.children.length === 1 && zdiv.children[0].className === 'tcsuspect' && typeof zdiv.children[0].listeners.click === 'function', 'a blocking zone gets a banner with a click handler');
  ctx.renderTcSuspectBanner(zdiv, 2);
  assert(zdiv.children.length === 2 && zdiv.children[0].listeners.click === undefined, 'a warn zone gets a banner without a button');

  // the button: kcConfirm first, then the POST on the narrow zones route, then reload
  confirmAnswer = false;
  await ctx.tcSuspectChecked(1);
  assert(calls.confirm.length === 1 && calls.fetch.length === 0, 'declining the confirm posts nothing');
  confirmAnswer = true;
  await ctx.tcSuspectChecked(1);
  assert(calls.fetch.length === 1 && calls.fetch[0].url === '/api/zones/pid' && calls.fetch[0].opts.method === 'POST' &&
         calls.fetch[0].opts.body === 'zone=1&tc_checked=1', 'confirming posts zone=1&tc_checked=1 to /api/zones/pid');
  assert(calls.loads === 1 && calls.alert.length === 0, 'success reloads the page data');
  fetchReply = { ok: false, error: 'a profile or autotune run is active' };
  await ctx.tcSuspectChecked(1);
  assert(calls.alert.length === 1 && calls.alert[0].indexOf('run is active') !== -1 && calls.loads === 1, 'a refusal (409 while running) is shown and nothing reloads');

  assert(ctx.startRefusalHref('tc_suspect') === '/settings/zones', 'a suspect-thermocouple start refusal links the zones page');
  assert(ctx.startRefusalHref('tc_fault') === '/settings/zones', 'a faulted-thermocouple start refusal links the zones page');
  assert(ctx.startRefusalHref('pid_missing') === '/settings/zones', 'decision 71: a zone with no PID constants links the zones page');
  ctx.zoneName = (zi) => ctx.window.kcEscapeHtml(zi === 1 ? 'Top <b>' : (zi === 2 ? 'Own <i>' : 'Zone ' + (zi + 1))); /* the real zoneName() escapes its output */
  ctx.window.kcEscapeHtml = (t) => String(t).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 0 }) === '', 'decision 71: no note for a zone that is not riding through');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 1, rtf: 1 }).indexOf('following Top &lt;b&gt;') !== -1, 'decision 71: the note names the followed zone, escaped');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 1, rtf: 1, rtc: 1 }).indexOf('the firing stops after 15 minutes of this in total') !== -1, 'rtlimit: the following note states the 15 minute limit');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 1, rtf: 1, rtj7: 1, rtc: 1 }).indexOf('at most 15 minutes in total') !== -1, 'rtlimit: the J7 note states the 15 minute limit');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 2, rtf: -1 }).indexOf('15 minutes') === -1, 'rtlimit: a monitor-only / OFF-mode zone (no rtc) gets no 15 minute statement');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 2, rtf: -1, rtc: 1 }).indexOf('15 minutes') !== -1, 'rtlimit: a heater zone with no model states the limit');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 2, rtf: -1, rtj7: 1 }).indexOf('15 minutes') === -1, 'rtlimit: a J7 note for a zone that does not count (no rtc) has no 15 minute statement');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 1, rtf: 1, rtc: 1, faulted: true }) === '', 'rtlimit: no ride-through note next to a FAULTED zone');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 1, rtf: 1 }).indexOf('Own &lt;i&gt;:') !== -1, 'decision 71: the failed zone name is escaped too');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 2, rtf: -1 }).indexOf('heat off (no model)') !== -1, 'decision 71: heat off note');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 1, rtf: 1, rtj7: 1 }).indexOf("the safety board's thermocouple (J7) is lost") !== -1, 'j7ride: a J7 zone ride-through note says so in plain words');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 1, rtf: 1, rtj7: 1 }).indexOf('fix the connector before the next firing') !== -1, 'j7ride: the J7 note tells the operator what to do');
  assert(ctx.rideThroughNoteHtml({ zone: 2, rt: 1, rtf: 1 }).indexOf('J7') === -1, 'j7ride: an ordinary zone note never mentions J7');
  assert(ctx.startRefusalHref('safety_trip') === '/readiness#safety_trip', 'other refusals still link their readiness item');

  console.log('\n' + passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();
