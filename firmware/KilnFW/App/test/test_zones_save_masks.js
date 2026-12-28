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
    addEventListener() {}, kcUnit: require('./_kcunit_real.js').makeKcUnit('c'),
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
  /* BACKUP-GAPS F9: the largest valid save must fit ZONES_BODY_MAX. The stub page posts one zone with short values, so
   * widen every posted value to its longest legal text: numbers 23 chars (zones_http_post's float field cap), a name 15
   * characters each percent-encoded to 9 bytes (3-byte UTF-8 per char), three zones; global (non-z) fields once. */
  {
    const hdr = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'zones_http_internal.h'), 'utf8');
    const lim = /#define\s+ZONES_BODY_MAX\s+(\d+)/.exec(hdr);
    const limit = lim ? parseInt(lim[1], 10) : 0;
    let zoneBytes = 0, globalBytes = 0;
    body.split('&').forEach((kv) => {
      const eq = kv.indexOf('=');
      const key = kv.slice(0, eq);
      const w = /^z\d+_name$/.test(key) ? 15 * 9 : 23;
      const size = key.length + 1 + Math.max(w, kv.length - eq - 1) + 1;
      if (/^z\d+_/.test(key)) zoneBytes += size; else globalBytes += size;
    });
    const worst = globalBytes + 3 * zoneBytes;
    ok(limit > 0 && worst <= limit, 'largest valid save (3 zones, every field at its longest: ' + worst + ' B) fits ZONES_BODY_MAX (' + limit + ')');
    ok(limit >= 8192, 'ZONES_BODY_MAX is at least 8192');
  }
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
  await tcCase('zone with no thermocouple chosen is refused, 1-based', [mkTc('')], /each heater zone needs exactly one thermocouple \(zone 1 has none chosen\)/);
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
  /* Save against LIVE J7 selects: a J7 zone whose tc-group select still holds a stale source posts 255. */
  const j7src = stub('0');
  j7src.querySelector = (q) => (q === '.thermosel' ? { value: '3' }
    : (q === '.groupsrc[data-group="tc"]' ? stub('1') : stub(/src/.test(q) ? '255' : '0')));
  r.els.zones.querySelectorAll = (q) => (q === '.zone' ? [j7src] : []);
  const zdBefore = r.sandbox.zoneDiv;
  r.sandbox.zoneDiv = (k) => (k === 0 ? j7src : null);
  r.els.saveBtn.fire('click');
  await flush();
  ok((posts[posts.length - 1] || '').split('&').indexOf('z0_settings_source_tc=255') >= 0,
    'a live-J7 zone posts z0_settings_source_tc=255 even though its select holds 1');
  r.sandbox.zoneDiv = zdBefore;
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
  ok(selectedOf(0) === '|Choose one... (none is fine for an on/off zone)', 'mask 0 shows the placeholder (' + selectedOf(0) + ')');
  ok(selectedOf(3) === '|Choose one... (none is fine for an on/off zone)', 'multi-bit mask 3 shows the placeholder (' + selectedOf(3) + ')');
  ok(selectedOf(16) === '|Choose one... (none is fine for an on/off zone)', 'mask 16 (single bit above 3) shows the placeholder (' + selectedOf(16) + ')');
  ok(selectedOf(0x12) === '|Choose one... (none is fine for an on/off zone)', 'mask 0x12 (bit above 3) shows the placeholder, not TC1 (' + selectedOf(0x12) + ')');
  ok(sbx.kzThermoBit(8) === 3 && sbx.kzThermoBit(4) === 2 && sbx.kzThermoBit(2) === 1 && sbx.kzThermoBit(1) === 0, 'kzThermoBit maps 1/2/4/8 to 0..3');

  /* HIGH: every user-visible zone number is 1-based. The option text of a "same as" select must
   * match the card heading of the source zone (real zoneBlock / settingsSourceOptionsHtml output). */
  const zonesList = [{ name: 'Alpha', thermo_mask: 1 }, { name: 'Beta', thermo_mask: 2 }, { name: 'Gamma', thermo_mask: 4 }];
  sbx.current = { thermo_count: 3, relay_count: 1, zones: zonesList };
  const headingOf = (k) => { const m = /<h2>(Zone [0-9]+)<\/h2>/.exec(sbx.zoneBlock(zonesList[k], k, 1, 3).innerHTML); return m ? m[1] : 'NOHEADING'; };
  const optsFor = (i, group) => {
    const out = []; const re = /<option value="([0-9]+)">([^<]*)<\/option>/g; let om;
    const htm = sbx.settingsSourceOptionsHtml(i, 3, zonesList, group);
    while ((om = re.exec(htm)) !== null) out.push([om[1], om[2]]);
    return out;
  };
  for (const grp of [undefined, 'limits']) {
    const o = optsFor(2, grp);
    ok(o.length === 3 || o.length === 2, 'options listed for zone 3 (' + o.map((x) => x[1]).join('|') + ')');
    let allMatch = true;
    for (const [val, text] of o) {
      if (val === '255') continue;
      if (text.indexOf('Same as ' + headingOf(parseInt(val, 10)).toLowerCase()) !== 0) allMatch = false;
    }
    ok(allMatch && /Same as zone 1 \(Alpha\)/.test(o.map((x) => x[1]).join('|')), 'option text matches the source card heading, 1-based (' + o.map((x) => x[1]).join('|') + ')');
  }
  ok(headingOf(0) === 'Zone 1' && headingOf(2) === 'Zone 3', 'zone card headings are 1-based (' + headingOf(0) + ',' + headingOf(2) + ')');
  ok(/from zone 2<\/label>/.test(sbx.zoneBlock(zonesList[0], 0, 1, 3).innerHTML) && !/from zone 0</.test(sbx.zoneBlock(zonesList[1], 1, 1, 3).innerHTML),
    'coupling cell labels are 1-based');
  /* MED-2: a stored J7 zone is never offered as a tc-group source (other groups still offer it). */
  sbx.current = { thermo_count: 3, relay_count: 1, zones: [{ name: 'A', thermo_mask: 8 }, { name: 'B', thermo_mask: 2 }, { name: 'C', thermo_mask: 4 }] };
  const realZoneDiv = sbx.zoneDiv;
  sbx.zoneDiv = () => null; /* no rendered block: the stored config decides */
  const tcOpts = sbx.settingsSourceOptionsHtml(1, 3, sbx.current.zones, 'tc');
  ok(!/value="0"/.test(tcOpts) && /value="2"/.test(tcOpts), 'tc group does not offer the J7 zone 1 but offers zone 3');
  ok(/value="0"/.test(sbx.settingsSourceOptionsHtml(1, 3, sbx.current.zones, 'limits')), 'a non-tc group still offers the J7 zone');
  ok(/value="0"/.test(sbx.settingsSourceOptionsHtml(1, 3, sbx.current.zones)), 'the whole-zone select still offers the J7 zone');
  sbx.zoneDiv = realZoneDiv;

  /* LOW-2: the change listener on a .thermosel re-runs updateThermoWarnings(). */
  let warnRuns = 0;
  const realWarn = sbx.updateThermoWarnings;
  sbx.updateThermoWarnings = () => { warnRuns++; };
  const changeFn = (r.els.zones._handlers.change || [])[0];
  ok(typeof changeFn === 'function', 'the zones container has a delegated change listener');
  sbx.zoneDiv = () => null;
  changeFn({ target: { closest: () => null, classList: { contains: (c) => c === 'thermosel' } } });
  ok(warnRuns === 1, 'a .thermosel change re-runs updateThermoWarnings (' + warnRuns + ')');
  sbx.zoneDiv = realZoneDiv;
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
  const safetyRun = async (label, zonesJson, expectPost, re, expectPostZero) => {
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
    if (expectPostZero) ok(sposts.length === 1 && sposts[0].split('&').indexOf('z0_thermo_mask=0') >= 0, label + ' (' + sposts.length + ' posts ' + smsg + ')');
    else if (expectPost) ok(sposts.length === 1 && sposts[0].split('&').indexOf('z0_thermo_mask=' + expectPost) >= 0, label + ' (' + sposts.length + ' posts)');
    else ok(sposts.length === 0 && re.test(smsg), label + ' (' + smsg + ')');
  };
  for (const good of [1, 8]) {
    await safetyRun('safety_config posts stored mask ' + good + ' exactly once as z0_thermo_mask=' + good,
      { thermo_count: 1, relay_count: 1, zones: [{ thermo_mask: good, name: 'a' }], timing_profiles: [], relay_names: [], pc_link_abort_silence_ms: 0 }, good);
  }
  await safetyRun('safety_config posts an ON/OFF zone with mask 0 (z0_thermo_mask=0)',
    { thermo_count: 1, relay_count: 1, zones: [{ thermo_mask: 0, zone_type: 1, name: 'vent' }], timing_profiles: [], relay_names: [], pc_link_abort_silence_ms: 0 }, 0, null, true);
  await safetyRun('safety_config still refuses a heater zone with mask 0',
    { thermo_count: 1, relay_count: 1, zones: [{ thermo_mask: 0, zone_type: 0, name: 'h' }], timing_profiles: [], relay_names: [], pc_link_abort_silence_ms: 0 }, 0, /must use exactly one thermocouple/);
  await safetyRun('safety_config refuses thermo_count 0 before POST',
    { thermo_count: 0, relay_count: 0, zones: [], timing_profiles: [], relay_names: [], pc_link_abort_silence_ms: 0 }, 0,
    /at least one zone is required -- set the zone count on the zones page/);
  const shtmlAll = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'safety_config_page.html'), 'utf8');
  ok(/'<h3>Zone ' \+ \(i \+ 1\)/.test(shtmlAll), 'safety_config zone headings are 1-based');
  /* LOW-b: toggles and the Also-updated message are 1-based (heading is behaviour-tested above). */
  ok(/' Zone ' \+ \(i \+ 1\)/.test(html), 'zone enable toggle label is 1-based');
  ok(/Also updated zone' \+ \(dependents.length > 1 \? 's' : ''\) \+ ' ' \+ dependents.map\(function \(d\) \{ return d \+ 1; \}\)/.test(html), 'Also updated message is 1-based');
  /* INFO: reboot note near Save. */
  ok(/applied as soon as Save succeeds \(no reboot\)/.test(html) && !/only after the board reboots/.test(html), 'zones page says a TC/type change needs no reboot');
  /* MED-3: never auto-assign a TC to a visible stored zone; grown rows pick hidden/unused channels. */
  const threeZones = [{ thermo_mask: 1 }, { thermo_mask: 2 }, { thermo_mask: 4 }];
  const e1 = sbx.kzEffectiveMasks(2, threeZones, 1);
  ok(e1[0] === 1 && e1[1] === 2, 'stored count 1 grown to 2: zone 2 keeps its hidden TC1 (' + e1.join(',') + ')');
  const e2 = sbx.kzEffectiveMasks(3, [{ thermo_mask: 2 }, { thermo_mask: 2 }, { thermo_mask: 2 }], 1);
  ok(e2[0] === 2 && e2[1] === 1 && e2[2] === 4, 'grown zones skip a channel a visible zone holds (' + e2.join(',') + ')');
  const e3 = sbx.kzEffectiveMasks(2, [{ thermo_mask: 3 }, { thermo_mask: 16 }], 2);
  ok(e3[0] === 3 && e3[1] === 16, 'visible stored zones keep an invalid mask as is, no auto-assign (' + e3.join(',') + ')');
  const e4 = sbx.kzEffectiveMasks(2, [{ thermo_mask: 8 }, { thermo_mask: 1 }], 2);
  ok(e4[0] === 8 && e4[1] === 1, 'valid stored masks incl. J7 are kept (' + e4.join(',') + ')');
  const e5 = sbx.kzEffectiveMasks(2, [{ thermo_mask: 0 }, { thermo_mask: 0 }], 2);
  ok(e5[0] === 0 && e5[1] === 0, 'a visible zone with mask 0 stays 0 (placeholder), not TC0 (' + e5.join(',') + ')');
  const e6 = sbx.kzEffectiveMasks(2, [{ thermo_mask: 1 }, { thermo_mask: 8 }, { thermo_mask: 8 }], 1);
  ok(e6[1] === 2, 'a hidden J7 mask is never carried into a grown zone (' + e6.join(',') + ')');
  const e7 = sbx.kzEffectiveMasks(4, [{ thermo_mask: 1 }, { thermo_mask: 2 }, { thermo_mask: 4 }, { thermo_mask: 0 }], 3);
  ok(e7[3] === 0, 'all of TC0..TC2 used: a grown row gets the placeholder 0 (' + e7.join(',') + ')');
  const eo1 = sbx.kzEffectiveMasks(2, [{ thermo_mask: 1 }, { thermo_mask: 0, zone_type: 1 }], 1);
  ok(eo1[1] === 0, 'ONOFF-TC: a grown ON/OFF row is never auto-assigned a TC (' + eo1.join(',') + ')');
  const eo2 = sbx.kzEffectiveMasks(2, [{ thermo_mask: 1 }, { thermo_mask: 0, zone_type: 0 }], 1);
  ok(eo2[1] === 2, 'ONOFF-TC: a grown heater row still gets the lowest unused TC (' + eo2.join(',') + ')');
  const sc = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'safety_config_page.html'), 'utf8');
  ok(/!\(tm === 0 && z\.zone_type === 1\)\) badTcZone/.test(sc), 'ONOFF-TC: safety_config badTcZone check allows mask 0 for ON/OFF zones only');
  /* renderZones applies the effective masks (3-entry GET, count grown from 1 to 2, zone 1 hidden mask TC1). */
  const seen = [];
  const realBlock = sbx.zoneBlock;
  sbx.zoneBlock = (zz, ii) => { seen.push(zz.thermo_mask); return stub('0'); };
  sbx.current = { thermo_count: 1, relay_count: 1, zones: [{ name: 'a', thermo_mask: 2 }, { name: 'b', thermo_mask: 2 }, { name: 'c', thermo_mask: 4 }] };
  r.els.thermoCount.value = '2'; r.els.relayCount.value = '1';
  let renderErr = '';
  try { sbx.renderZones(); } catch (e) { renderErr = String(e); }
  sbx.zoneBlock = realBlock;
  ok(seen.length === 2 && seen[0] === 2 && seen[1] === 1, 'renderZones keeps visible zone 1 at TC1 and gives grown zone 2 the unused TC0 (' + seen.join(',') + ' ' + renderErr + ')');
  /* LOW-4: device JSON zone indices are 0-based; every displayed zone number adds 1. */
  sbx.thermoCountForRga = () => 2;
  sbx.renderRga({ available: true, n: 2, zones: [0, 1], lambda: [[1.0, 0.1], [0.1, 1.0]], det: 1 });
  const rgaHtml = r.els.rgaMatrix.innerHTML;
  ok(/<th>zone 1<\/th>/.test(rgaHtml) && /<th>zone 2<\/th>/.test(rgaHtml) && !/<th>zone 0<\/th>/.test(rgaHtml), 'RGA headers are 1-based');
  ok(/Computed over zones 1, 2 only/.test(rgaHtml), 'RGA "Computed over" is 1-based (' + rgaHtml.replace(/<[^>]*>/g, ' ').slice(-120) + ')');
  ok(/worst: zone [12] at/.test(rgaHtml) && !/worst: zone 0 /.test(rgaHtml), 'RGA ok verdict worst zone is 1-based');
  const statsHtml = String(sbx.renderFiringStatsTable([{ zone: 0, stats: { sample_count: 5, mean_error_c: 1 }, gains: null }], 'cap', true));
  ok(/<td>Zone 1<\/td>/.test(statsHtml), 'firing-stats row for device zone 0 reads Zone 1 (' + statsHtml.slice(0, 80) + ')');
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
