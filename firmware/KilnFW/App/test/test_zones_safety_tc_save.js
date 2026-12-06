/* Behavioural pin for zones_page.html's safety thermocouple type save: TC-only change skips the
 * zones POST, a zones edit POSTs zones then the commissioning route (id 261), and a refused TC write
 * says so instead of "Save failed:". Same harness as test_zones_save_masks.js.
 * Run: node firmware/KilnFW/App/test/test_zones_safety_tc_save.js */
/* (harness text from test_zones_save_masks.js) A zone with every mask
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
  async function scenario(label, dirtyZones, tcReply, check) {
    const calls = [];
    const zdiv = stub('0');
    const extra = {
      fetch(url, init) {
        const method = (init && init.method) || 'GET';
        calls.push(method + ' ' + url + (init && init.body && url.indexOf('/api/safety') === 0 ? ' ' + init.body : ''));
        if (url.indexOf('/api/safety/commissioning') === 0) {
          return Promise.resolve(tcReply);
        }
        if (url.indexOf('/api/zones') === 0) {
          if (method === 'POST') return Promise.resolve(jsonResp({ ok: true }));
          return Promise.resolve(jsonResp({ thermo_count: 1, relay_count: 4, generation: 9, max_simultaneous_relays: 1, zones: [], timing_profiles: [] }));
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
    r.els.thermoCount.value = '1'; r.els.maxSimultaneous.value = '1';
    r.els.zones.querySelectorAll = (q) => (q === '.zone' ? [zdiv] : []);
    r.els.safetyTcType.value = '2';
    r.els.safetyTcType.fire('change');
    if (dirtyZones) r.els.maxSimultaneous.fire('input');
    calls.length = 0;
    r.els.saveBtn.fire('click');
    await flush(); await flush();
    check(calls, r.els.msg.textContent, label);
  }
  const okReply = jsonResp({ ok: true });
  const badReply = { ok: false, status: 409, text: () => Promise.resolve(JSON.stringify({ ok: false, reason: 'firing in progress' })) };
  await scenario('TC-only', false, okReply, (calls, msg, l) => {
    ok(!calls.some((c) => c.indexOf('POST /api/zones') === 0), l + ': no zones POST (' + calls.join(' | ') + ')');
    ok(calls.some((c) => c === 'POST /api/safety/commissioning id=261&value=2&commit=1'), l + ': commissioning id 261 posted');
  });
  await scenario('zones+TC', true, okReply, (calls, msg, l) => {
    const iz = calls.findIndex((c) => c.indexOf('POST /api/zones') === 0);
    const ig = calls.findIndex((c, i) => i > iz && c === 'GET /api/zones');
    const it = calls.findIndex((c) => c.indexOf('POST /api/safety/commissioning') === 0);
    ok(iz >= 0 && ig > iz && it > ig, l + ': zones POST, then generation re-read, then TC POST (' + calls.join(' | ') + ')');
  });
  await scenario('TC refused', false, badReply, (calls, msg, l) => {
    ok(/NOT changed/.test(msg) && /firing in progress/.test(msg), l + ': message names the refusal (' + msg + ')');
    ok(msg.indexOf('Save failed') < 0, l + ': not reported as "Save failed"');
  });
  if (failed) { console.log(failed + ' failed'); process.exit(1); }
  console.log('all passed');
})().catch((e) => { console.log('FAIL: unexpected ' + (e && e.stack || e)); process.exit(1); });
