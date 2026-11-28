/* BENCHFX12 LOW-1: behavioural pin for zones_page.html's Save handler. A zone with every mask
 * checkbox unchecked (masks 0) must still POST z0_ct_mask=0 and z0_relay_mask=0, because the
 * firmware omit-DEFAULTS an absent mask. Any conditional/early-return form of the mask pushes
 * skips exactly this input. Boots the real inline script via _page_vm.js (like
 * test_unsaved_guard_pages.js) and clicks Save with one stub zone block.
 * Run: node firmware/KilnFW/App/test/test_zones_save_masks.js */
'use strict';
const fs = require('fs');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { runPageScript, flush, makeEl } = require('./_page_vm.js');

let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }

function jsonResp(obj) {
  return { ok: true, status: 200, json: () => Promise.resolve(obj), text: () => Promise.resolve(JSON.stringify(obj)) };
}

/* Generic stack/field stub: any querySelector yields another stub with value '0'; *src selects
 * read 255 (own settings, no inheritance); mask checkbox lists are empty. */
function stub(value) {
  const e = makeEl('stub');
  e.value = value;
  e.dataset = { index: '0', timingProfile: '0', modelK: '0', modelTau: '0', modelDead: '0', bit: '0' };
  e.querySelector = (q) => stub(/src/.test(q) ? '255' : '0');
  e.querySelectorAll = () => [];
  return e;
}

(async () => {
  const html = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'zones_page.html'), 'utf8');
  const re = /<script>([\s\S]*?)<\/script>/g;
  let m, last = null;
  while ((m = re.exec(html)) !== null) last = m[1];
  const posts = [];
  const zdiv = stub('0');
  const extra = {
    fetch(url, init) {
      if (url.indexOf('/api/zones') === 0) {
        if (init && init.method === 'POST') { posts.push(init.body); return Promise.resolve(jsonResp({ ok: true })); }
        return Promise.resolve(jsonResp({ thermo_count: 1, relay_count: 1, max_simultaneous_relays: 1, zones: [], timing_profiles: [] }));
      }
      return new Promise(() => {});
    },
    kcFetchWithSafetyAck(url, init) { return extra.fetch(url, init); },
    setInterval() { return 0; }, clearInterval() {},
    kcIsAuthCancelled: () => false, kcConfirm: () => Promise.resolve(true),
    kcEscapeHtml: (s) => String(s), matchMedia: () => ({ matches: false }),
    addEventListener() {},
  };
  const sel = new Proxy({}, {
    has: () => true,
    get: (t, q) => (q === 'hasOwnProperty' ? undefined : zdiv),
    getOwnPropertyDescriptor: () => ({ value: zdiv, enumerable: true, configurable: true }),
  });
  const r = runPageScript('<script>' + last + '</script>', { extra, selectors: sel });
  await flush();
  r.els.thermoCount.value = '1'; r.els.relayCount.value = '1'; r.els.maxSimultaneous.value = '1';
  r.els.zones.querySelectorAll = (q) => (q === '.zone' ? [zdiv] : []);
  r.els.saveBtn.fire('click');
  await flush();
  ok(posts.length === 1, 'Save with all-unchecked masks posts to /api/zones (' + posts.length + ' posts, msg: ' + r.els.msg.textContent + ')');
  const body = posts[0] || '';
  const parts = body.split('&');
  ok(parts.indexOf('z0_thermo_mask=1') >= 0, 'POST body carries z0_thermo_mask=1 (the single thermocouple select reads 0 = TC0)');
  ok(parts.indexOf('z0_ct_mask=0') >= 0, 'POST body carries z0_ct_mask=0');
  ok(parts.indexOf('z0_relay_mask=0') >= 0, 'POST body carries z0_relay_mask=0');
  /* Owner 2026-11-28: one zone, one thermocouple. Blank, shared and zero-zone saves must not POST. */
  const mkTc = (val, index) => {
    const z = stub('0');
    z.dataset.index = String(index === undefined ? 0 : index);
    const base = z.querySelector;
    z.querySelector = (q) => (q === '.thermosel' ? { value: val } : base(q));
    return z;
  };
  const tcCase = async (label, zs, re) => {
    const n = posts.length;
    r.els.zones.querySelectorAll = (q) => (q === '.zone' ? zs : []);
    r.els.saveBtn.fire('click');
    await flush();
    ok(posts.length === n && re.test(r.els.msg.textContent), label + ' (' + r.els.msg.textContent + ')');
  };
  await tcCase('zone with no thermocouple chosen is refused, 1-based', [mkTc('')], /each zone needs exactly one thermocouple \(zone 1 has none chosen\)/);
  await tcCase('two zones sharing a thermocouple are refused, both named', [mkTc('1', 0), mkTc('1', 1)], /zone 1 and zone 2\b/);
  await tcCase('zero zones are refused', [], /at least one zone is required/);
  const nOk = posts.length;
  r.els.zones.querySelectorAll = (q) => (q === '.zone' ? [mkTc('2')] : []);
  r.els.saveBtn.fire('click');
  await flush();
  ok(posts.length === nOk + 1 && /z0_thermo_mask=4/.test(posts[posts.length - 1]), 'a single chosen thermocouple posts its one-bit mask');

  /* MED-1: a J7 zone (select value 3) posts thermo_mask 8 and cal 0 even when the cal field holds 2.5. */
  const stubCal = (value, cal) => {
    const e = stub(value);
    e.querySelector = (q) => (q === '.cal' ? stubCal(cal, cal) : stubCal(/src/.test(q) ? '255' : '0', cal));
    return e;
  };
  const j7 = stub('0');
  const j7base = j7.querySelector;
  j7.querySelector = (q) => (q === '.thermosel' ? { value: '3' } : stubCal(/src/.test(q) ? '255' : '0', '2.5'));
  const nJ7 = posts.length;
  r.els.zones.querySelectorAll = (q) => (q === '.zone' ? [j7] : []);
  r.els.saveBtn.fire('click');
  await flush();
  const jb = (posts[posts.length - 1] || '').split('&');
  ok(posts.length === nJ7 + 1 && jb.indexOf('z0_thermo_mask=8') >= 0, 'select on J7 posts z0_thermo_mask=8 (' + r.els.msg.textContent + ')');
  ok(jb.indexOf('z0_cal=0') >= 0, 'J7 zone posts z0_cal=0 although the cal field holds 2.5');
  /* A non-J7 zone with the same cal stub keeps its offset (so the cal-0 assertion is not vacuous). */
  const tc0 = stub('0');
  tc0.querySelector = (q) => (q === '.thermosel' ? { value: '0' } : stubCal(/src/.test(q) ? '255' : '0', '2.5'));
  r.els.zones.querySelectorAll = (q) => (q === '.zone' ? [tc0] : []);
  r.els.saveBtn.fire('click');
  await flush();
  ok((posts[posts.length - 1] || '').split('&').indexOf('z0_cal=2.5') >= 0, 'a TC0 zone keeps z0_cal=2.5');

  /* MED-1/INFO-1: render zoneBlock() for each stored mask and read the selected option. */
  const sbx = r.sandbox;
  sbx.document.createElement = () => {
    const d = makeEl('zone');
    d.querySelector = () => stub('0'); d.querySelectorAll = () => [];
    return d;
  };
  const selectedOf = (mask) => {
    const d = sbx.zoneBlock({ thermo_mask: mask, name: 'z' }, 0, 1, 1);
    const m = /<select class="thermosel">([\s\S]*?)<\/select>/.exec(d.innerHTML);
    if (!m) return 'NOSELECT';
    const sel = /<option value="([^"]*)" selected>([^<]*)</.exec(m[1]);
    return sel ? sel[1] + '|' + sel[2] : 'NONE';
  };
  ok(selectedOf(1) === '0|TC0', 'mask 1 selects TC0 (' + selectedOf(1) + ')');
  ok(selectedOf(2) === '1|TC1', 'mask 2 selects TC1 (' + selectedOf(2) + ')');
  ok(selectedOf(4) === '2|TC2', 'mask 4 selects TC2 (' + selectedOf(4) + ')');
  ok(selectedOf(8) === '3|Safety thermocouple (J7)', 'mask 8 selects J7 (' + selectedOf(8) + ')');
  ok(selectedOf(0) === '|Choose one...', 'mask 0 shows the placeholder (' + selectedOf(0) + ')');
  ok(selectedOf(3) === '|Choose one...', 'multi-bit mask 3 shows the placeholder (' + selectedOf(3) + ')');
  ok(selectedOf(16) === '|Choose one...', 'mask 16 (single bit above 3) shows the placeholder (' + selectedOf(16) + ')');
  ok(selectedOf(0x12) === '|Choose one...', 'mask 0x12 (bit above 3) shows the placeholder, not TC1 (' + selectedOf(0x12) + ')');
  ok(sbx.kzThermoBit(8) === 3 && sbx.kzThermoBit(4) === 2 && sbx.kzThermoBit(2) === 1 && sbx.kzThermoBit(1) === 0, 'kzThermoBit maps 1/2/4/8 to 0..3');

  /* LOW-5: a grown zone defaults to the lowest TC not used by another zone, else the placeholder. */
  ok(sbx.kzDefaultThermoMask(1, 2, [{ thermo_mask: 2 }]) === 1, 'new zone 2 with zone 1 on TC1 defaults to TC0, not its own index');
  ok(sbx.kzDefaultThermoMask(1, 2, [{ thermo_mask: 1 }]) === 2, 'new zone 2 with zone 1 on TC0 defaults to TC1');
  ok(sbx.kzDefaultThermoMask(0, 2, [{ thermo_mask: 1 }, { thermo_mask: 2 }]) === 1, 'the zone own stored mask is ignored when choosing its default');
  ok(sbx.kzDefaultThermoMask(3, 4, [{ thermo_mask: 1 }, { thermo_mask: 2 }, { thermo_mask: 4 }]) === 0, 'all TC0..TC2 used: placeholder (0)');

  /* LOW-2: the change listener on a .thermosel re-runs updateThermoWarnings(). */
  let warnRuns = 0;
  const realWarn = sbx.updateThermoWarnings;
  sbx.updateThermoWarnings = () => { warnRuns++; };
  const changeFn = (r.els.zones._handlers.change || [])[0];
  ok(typeof changeFn === 'function', 'the zones container has a delegated change listener');
  changeFn({ target: { classList: { contains: (c) => c === 'thermosel' } } });
  ok(warnRuns === 1, 'a .thermosel change re-runs updateThermoWarnings (' + warnRuns + ')');
  changeFn({ target: { classList: { contains: (c) => c === 'zonetype-not' } } });
  ok(warnRuns === 1, 'an unrelated control change does not re-run it');
  sbx.updateThermoWarnings = realWarn;

  /* INFO-2: safety_config_page.html reposts the stored thermo_mask; a legacy multi-bit/zero mask is refused up front. */
  for (const bad of [3, 0]) {
    const shtml = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'safety_config_page.html'), 'utf8');
    const sre = /<script>([\s\S]*?)<\/script>/g;
    let sm, slast = null;
    while ((sm = sre.exec(shtml)) !== null) if (sm[1].indexOf("getElementById('save')") >= 0) slast = sm[1];
    const sposts = [];
    const zonesJson = { thermo_count: 1, relay_count: 1, zones: [{ thermo_mask: bad, name: 'a' }], timing_profiles: [], relay_names: [], pc_link_abort_silence_ms: 0 };
    const zd = stub('0');
    const sx = {
      fetch(url, init) {
        if (url.indexOf('/api/zones') === 0) {
          if (init && init.method === 'POST') { sposts.push(init.body); return Promise.resolve(jsonResp({ ok: true })); }
          return Promise.resolve(jsonResp(zonesJson));
        }
        return new Promise(() => {});
      },
      setInterval() { return 0; }, clearInterval() {}, kcIsAuthCancelled: () => false,
      kcEscapeHtml: (x) => String(x), matchMedia: () => ({ matches: false }), addEventListener() {},
    };
    const sr = runPageScript('<script>' + slast + '</script>', { extra: sx, groups: { '#zones .zone': [zd], '#profiles .zone': [] } });
    await flush();
    sr.els.save.fire('click');
    await flush();
    const smsg = (sr.els.msg && sr.els.msg.textContent) || '';
    ok(sposts.length === 0 && /zone 1 must use exactly one thermocouple -- fix it on the zones page/.test(smsg), 'safety_config refuses stored mask ' + bad + ' before POST (' + smsg + ')');
  }
  /* LOW-d: valid single masks 1 and 8 post exactly once, carrying z0_thermo_mask=<m>. LOW-e: zero zones refused. */
  const safetyRun = async (label, zonesJson, expectPost, re) => {
    const shtml = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'safety_config_page.html'), 'utf8');
    const sre = /<script>([\s\S]*?)<\/script>/g;
    let sm, slast = null;
    while ((sm = sre.exec(shtml)) !== null) if (sm[1].indexOf("getElementById('save')") >= 0) slast = sm[1];
    const sposts = [];
    const zd = stub('0');
    const sx = {
      fetch(url, init) {
        if (url.indexOf('/api/zones') === 0) {
          if (init && init.method === 'POST') { sposts.push(init.body); return Promise.resolve(jsonResp({ ok: true })); }
          return Promise.resolve(jsonResp(zonesJson));
        }
        return new Promise(() => {});
      },
      setInterval() { return 0; }, clearInterval() {}, kcIsAuthCancelled: () => false,
      kcEscapeHtml: (x) => String(x), matchMedia: () => ({ matches: false }), addEventListener() {},
    };
    const sr = runPageScript('<script>' + slast + '</script>', { extra: sx, groups: { '#zones .zone': zonesJson.thermo_count ? [zd] : [], '#profiles .zone': [] } });
    await flush();
    sr.els.save.fire('click');
    await flush();
    const smsg = (sr.els.msg && sr.els.msg.textContent) || '';
    if (expectPost) ok(sposts.length === 1 && sposts[0].split('&').indexOf('z0_thermo_mask=' + expectPost) >= 0, label + ' (' + sposts.length + ' posts)');
    else ok(sposts.length === 0 && re.test(smsg), label + ' (' + smsg + ')');
  };
  for (const good of [1, 8]) {
    await safetyRun('safety_config posts stored mask ' + good + ' exactly once as z0_thermo_mask=' + good,
      { thermo_count: 1, relay_count: 1, zones: [{ thermo_mask: good, name: 'a' }], timing_profiles: [], relay_names: [], pc_link_abort_silence_ms: 0 }, good);
  }
  await safetyRun('safety_config refuses thermo_count 0 before POST',
    { thermo_count: 0, relay_count: 0, zones: [], timing_profiles: [], relay_names: [], pc_link_abort_silence_ms: 0 }, 0,
    /at least one zone is required -- set the zone count on the zones page/);
  const shtmlAll = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'safety_config_page.html'), 'utf8');
  ok(/'<h3>Zone ' \+ \(i \+ 1\)/.test(shtmlAll), 'safety_config zone headings are 1-based');
  /* LOW-b: zones page headings and toggles are 1-based. */
  ok(/<h2>Zone ' \+ \(i \+ 1\) \+ '<\/h2>/.test(html), 'zone card heading is 1-based');
  ok(/' Zone ' \+ \(i \+ 1\)/.test(html), 'zone enable toggle label is 1-based');
  ok(/Also updated zone' \+ \(dependents.length > 1 \? 's' : ''\) \+ ' ' \+ dependents.map\(function \(d\) \{ return d \+ 1; \}\)/.test(html), 'Also updated message is 1-based');
  ok(/if \(\(z\.thermo_mask \|\| 0\) !== effMasks\[i\]\) \{ z = Object\.assign\(\{\}, z, \{ thermo_mask: effMasks\[i\] \}\)/.test(html) && /thermo_mask: effMasks\[i\], cal_offset_c/.test(html), 'renderZones applies the effective masks to rendered zones');
  /* INFO: reboot note near Save. */
  ok(/takes effect on the MAX31856 chip only after the board reboots/.test(html), 'zones page says a TC/type change needs a reboot');
  /* LOW-a: with the real 3-entry GET, a grown zone never reuses a hidden zone's mask. */
  const threeZones = [{ thermo_mask: 1 }, { thermo_mask: 2 }, { thermo_mask: 4 }];
  const e1 = sbx.kzEffectiveMasks(2, threeZones, 1);
  ok(e1[0] === 1 && e1[1] === 2, 'stored count 1 grown to 2: zone 2 gets TC1 (' + e1.join(',') + ')');
  const e2 = sbx.kzEffectiveMasks(3, [{ thermo_mask: 2 }, { thermo_mask: 2 }, { thermo_mask: 2 }], 1);
  ok(e2[0] === 2 && e2[1] === 1 && e2[2] === 4, 'grown zones skip a channel a visible zone holds (' + e2.join(',') + ')');
  const e3 = sbx.kzEffectiveMasks(2, [{ thermo_mask: 3 }, { thermo_mask: 16 }], 2);
  ok(e3[0] === 1 && e3[1] === 2, 'non-single-bit stored masks get defaults (' + e3.join(',') + ')');
  const e4 = sbx.kzEffectiveMasks(2, [{ thermo_mask: 8 }, { thermo_mask: 1 }], 2);
  ok(e4[0] === 8 && e4[1] === 1, 'valid stored masks incl. J7 are kept (' + e4.join(',') + ')');
  /* B1/B5: two zones ticking the same relay bit must not POST; the inline error names both zones. */
  const mkZone = (checked) => {
    const z = stub('0');
    const box = makeEl('relaybit'); box.checked = checked; box.dataset = { bit: '0' };
    z.querySelectorAll = (q) => (q === '.relaybit' ? [box] : []);
    return z;
  };
  r.els.zones.querySelectorAll = (q) => (q === '.zone' ? [mkZone(true), mkZone(true)] : []);
  const before = posts.length;
  r.els.saveBtn.fire('click');
  await flush();
  ok(posts.length === before, 'overlapping relay bit across two zones does not POST');
  ok(/K3\/J8 is assigned to zone 1 and zone 2/.test(r.els.relayOverlapMsg.textContent), 'inline overlap error names relay and both zones (' + r.els.relayOverlapMsg.textContent + ')');
  /* LOW: each label is bound to the right bit (K3/J8=0, K5/J11=1, K2/J4=2, K1/J3=3). */
  const names = ['K3/J8', 'K5/J11', 'K2/J4', 'K1/J3'];
  for (let bit = 0; bit < 4; bit++) {
    const mkBit = () => {
      const z = stub('0');
      const box = makeEl('relaybit'); box.checked = true; box.dataset = { bit: String(bit) };
      z.querySelectorAll = (q) => (q === '.relaybit' ? [box] : []);
      return z;
    };
    r.els.zones.querySelectorAll = (q) => (q === '.zone' ? [mkBit(), mkBit()] : []);
    r.els.saveBtn.fire('click');
    await flush();
    ok(r.els.relayOverlapMsg.textContent.indexOf(names[bit] + ' is assigned') === 0,
       'bit ' + bit + ' is labelled ' + names[bit] + ' (' + r.els.relayOverlapMsg.textContent + ')');
  }
  ok(/K3 \/ J8/.test(html) && /K1 \/ J3/.test(html), 'relay boxes use the remapped contactor names');
  ok(/K4 safety relay is fixed and not listed/.test(html), 'K4 note present');
  ok(/re-run Measure Normal Current/.test(html), 're-sweep prompt present');
  if (failed) { console.log(failed + ' failed'); process.exit(1); }
  console.log('all passed');
})().catch((e) => { console.log('FAIL: unexpected ' + (e && e.stack || e)); process.exit(1); });
