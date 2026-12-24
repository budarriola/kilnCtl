/* Behaviour test for the relay warm-start model override (owner 2026-12-13) on zones_page.html: a DONE relay
 * result whose plant model needs confirming (relay_model_needs_confirm) shows the reason and the unchecked
 * "Save the model anyway" box; the box never gates Accept; its state is sent as save_warm_model; temperatures
 * follow the selected unit. Real page functions run in a vm against a fake DOM.
 * Run: node firmware/KilnFW/App/test/test_autotune_relay_warm_override.js */
'use strict';
const fs = require('fs');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { runPageScript, flush, makeEl } = require('./_page_vm.js');
const dir = resolveDriversDir(__dirname);
const html = fs.readFileSync(resolveDriverFile(dir, 'zones_page.html'), 'utf8');
let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
process.on('unhandledRejection', () => {});

const esc = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
const jsonResp = (body) => ({ ok: true, status: 200, json: () => Promise.resolve(body), text: () => Promise.resolve(JSON.stringify(body)) });
const detailsEl = makeEl('details', {});
const anySel = new Proxy({}, { get: (t, k) => (k === 'details' ? detailsEl : null), getOwnPropertyDescriptor: () => ({ value: null, enumerable: true, configurable: true, writable: true }) });

async function page(unit) {
  const posts = [];
  const { els, sandbox } = runPageScript(html, {
    selectors: anySel,
    extra: {
      setInterval: () => 0, kcEscapeHtml: esc, escapeHtml: esc, kcUnit: require('./_kcunit_loader.js').loadKcUnit(unit), kcDur: require('./_kcdur_loader.js').loadKcDur({}).kcDur,
      kcConfirm: () => Promise.resolve(true), kcIsAuthCancelled: () => false,
      fetch: (url, opts) => { if (opts && opts.method === 'POST') posts.push({ url, body: opts.body }); return Promise.resolve(jsonResp({})); },
    },
  });
  await flush(5);
  return { els, sandbox, posts };
}

const relayDone = (extra) => Object.assign({
  state: 'done', method: 'relay', relay_valid: true, zone: 0, elapsed_s: 100, sample_count: 10, relay_cycles_used: 3,
  rule: 'tyreus_luyben', relay_ku: 1, relay_tu_s: 600, relay_amplitude_c: 2, proposed_kp: 1, proposed_ki: 0.01, proposed_kd: 0,
  actual_valid: false, model_valid: false, relay_model_ok: true, relay_model_needs_confirm: false, relay_t0_c: 25,
  relay_model_max_start_c: 40, relay_model_note: '',
}, extra || {});

async function poll(p, s) {
  p.sandbox.fetch = (url, opts) => { if (opts && opts.method === 'POST') p.posts.push({ url, body: opts.body }); return Promise.resolve(jsonResp(s)); };
  p.sandbox.pollAutotune();
  await flush(10);
}

(async () => {
  const p = await page('c');
  p.els.atSaveWarmModel.checked = true; /* stale tick from an earlier result */
  await poll(p, relayDone());
  ok(p.els.atWarmLabel.style.display === 'none', 'cold relay result: the warm-start box is hidden');
  ok(p.els.atSaveWarmModel.checked === false, 'cold relay result: a stale tick is cleared');
  ok(p.els.atStatus.innerHTML.indexOf('also saves the plant model') >= 0, 'cold relay result: the line says Accept also saves the model');
  ok(p.els.atAcceptBtn.disabled === false, 'cold relay result: Accept is enabled');

  await poll(p, relayDone({ relay_model_needs_confirm: true, relay_t0_c: 63 }));
  ok(p.els.atWarmLabel.style.display === '', 'warm relay result: the box is shown');
  ok(p.els.atSaveWarmModel.checked === false, 'warm relay result: unchecked by default');
  ok(/63/.test(p.els.atWarmReason.textContent) && /40/.test(p.els.atWarmReason.textContent) && /°C/.test(p.els.atWarmReason.textContent),
    'warm relay result: the reason names the start temperature and the cut in C');
  ok(p.els.atStatus.innerHTML.indexOf('gains only unless you confirm') >= 0, 'warm relay result: the line says gains only unless confirmed');
  ok(p.els.atAcceptBtn.disabled === false, 'warm relay result: the box does NOT gate Accept (gains-only accept stays possible)');
  ok(/Save the model anyway \(kiln was warm at start\)/.test(html), 'the box carries the owner-specified wording');
  p.els.atAcceptBtn.fire('click');
  await flush(5);
  ok(p.posts.length === 1 && /save_warm_model=0/.test(p.posts[0].body), 'unchecked: Accept posts save_warm_model=0');
  p.els.atSaveWarmModel.checked = true;
  p.els.atAcceptBtn.fire('click');
  await flush(5);
  ok(p.posts.length === 2 && /save_warm_model=1/.test(p.posts[1].body), 'checked: Accept posts save_warm_model=1');

  await poll(p, relayDone({ relay_model_ok: false, relay_model_note: 'K/|G| = 0.800 <= 1' }));
  ok(p.els.atWarmLabel.style.display === 'none' && p.els.atSaveWarmModel.checked === false, 'no model: the box is hidden and cleared');
  ok(p.els.atStatus.innerHTML.indexOf('No plant model derived') >= 0 && p.els.atStatus.innerHTML.indexOf('K/|G|') >= 0,
    'no model: the refusal note is shown');

  await poll(p, relayDone({ state: 'running', relay_model_needs_confirm: true, relay_t0_c: 63 }));
  ok(p.els.atWarmLabel.style.display === 'none', 'not DONE: the box is hidden even if the flag is stale');

  const pf = await page('f');
  await poll(pf, relayDone({ relay_model_needs_confirm: true, relay_t0_c: 63 }));
  ok(/145/.test(pf.els.atWarmReason.textContent) && /104/.test(pf.els.atWarmReason.textContent) && /°F/.test(pf.els.atWarmReason.textContent),
    'Fahrenheit: 63 C -> 145 and the 40 C cut -> 104, labelled F');

  console.log(failed ? failed + ' FAILED' : 'all passed');
  process.exit(failed ? 1 : 0);
})().catch((e) => { console.log('FAIL: exception ' + e.stack); process.exit(1); });
