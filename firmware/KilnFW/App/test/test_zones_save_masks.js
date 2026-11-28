/* BENCHFX12 LOW-1: behavioural pin for zones_page.html's Save handler. A zone with every mask
 * checkbox unchecked (masks 0) must still POST z0_ct_mask=0 and z0_ct_mask=0, because the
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
  const mkTc = (val) => {
    const z = stub('0');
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
  await tcCase('zone with no thermocouple chosen is refused', [mkTc('')], /each zone needs exactly one thermocouple/);
  await tcCase('two zones sharing a thermocouple are refused, both named', [mkTc('1'), mkTc('1')], /zone 0 and zone 0|zone [01] and zone [01]/);
  await tcCase('zero zones are refused', [], /at least one zone is required/);
  const nOk = posts.length;
  r.els.zones.querySelectorAll = (q) => (q === '.zone' ? [mkTc('2')] : []);
  r.els.saveBtn.fire('click');
  await flush();
  ok(posts.length === nOk + 1 && /z0_thermo_mask=4/.test(posts[posts.length - 1]), 'a single chosen thermocouple posts its one-bit mask');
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
