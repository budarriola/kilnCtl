// The real wizard page script (setup_wizard_page.html) in a node vm with a tiny fake DOM, but its fetch() goes to the real
// handlers of the loopback host front. No browser. Same extraction technique as test_setup_wizard.js.
import fs from 'node:fs';
import vm from 'node:vm';
import path from 'node:path';
import { webDir } from './hostlib.mjs';
function makeEl(id) {
  const l = {}, at = {};
  return { id: id || '', value: '', textContent: '', innerHTML: '', className: '', hidden: false, style: {}, dataset: {},
    classList: { add() {}, remove() {}, toggle() {}, contains() { return false; } }, children: [],
    addEventListener(t, f) { (l[t] = l[t] || []).push(f); }, appendChild(c) { this.children.push(c); return c; },
    setAttribute(k, v) { at[k] = String(v); }, getAttribute(k) { return k in at ? at[k] : null; }, removeAttribute(k) { delete at[k]; }, querySelector() { return null; }, querySelectorAll() { return []; } };
}
export function loadWizard(host, hash = '', unit = 'c') {
  const els = new Map();
  const document = { getElementById(id) { if (!els.has(id)) els.set(id, makeEl(id)); return els.get(id); }, createElement() { return makeEl(); }, addEventListener() {},
    querySelector() { return null; }, querySelectorAll() { return []; }, body: makeEl('body'), documentElement: makeEl('html') };
  const store = {};
  const sandbox = {
    document, window: { kcEscapeHtml: (s) => String(s), location: { hash, pathname: '/setup' } }, location: { hash, pathname: '/setup' },
    fetch: (url, opts = {}) => host.req((opts.method || 'GET'), url, opts.body === undefined ? undefined : String(opts.body)).then((r) => ({
      ok: r.status >= 200 && r.status < 300, status: r.status, json: () => Promise.resolve(JSON.parse(r.text)), text: () => Promise.resolve(r.text) })),
    localStorage: { getItem: (k) => (k in store ? store[k] : null), setItem: (k, v) => { store[k] = v; } }, console,
    setInterval: (f, ms) => { const t = setInterval(f, ms); t.unref && t.unref(); return t; }, clearInterval,
    setTimeout: (f, ms) => { const t = setTimeout(f, ms); t.unref && t.unref(); return t; }, clearTimeout,
  };
  sandbox.window.document = document; sandbox.Event = function (t) { this.type = t; }; sandbox.window.dispatchEvent = () => {};
  sandbox.window.addEventListener = () => {};
  vm.createContext(sandbox);
  const app = fs.readFileSync(path.join(webDir, 'app.js'), 'utf8');
  for (const mark of ['window.kcUnit = (function () {', 'window.kcKiln = (function () {']) {
    const s = app.indexOf(mark), e = app.indexOf('\n  })();', s) + '\n  })();'.length;
    vm.runInContext(app.slice(s, e), sandbox);
  }
  // the shared confirm-and-read-back code step 7 uses; every confirm box text is kept in ctx.__confirms and answered Yes
  vm.runInContext(fs.readFileSync(path.join(webDir, 'commissioning_shared.js'), 'utf8'), sandbox);
  sandbox.__confirms = [];
  sandbox.window.kcConfirm = (t) => { sandbox.__confirms.push(String(t)); return true; };
  if (unit !== 'c') sandbox.window.kcUnit.updateFromStatus({ temp_unit: unit });
  sandbox.globalThis = sandbox;
  const html = fs.readFileSync(path.join(webDir, 'setup_wizard_page.html'), 'utf8').replace(/<!--[\s\S]*?-->/g, (m) => m.replace(/[^\n]/g, ' '));
  const re = /<script(?![^>]*\bsrc=)[^>]*>([\s\S]*?)<\/script>/gi; let m, best = '';
  while ((m = re.exec(html))) if (m[1].length > best.length) best = m[1];
  new vm.Script(best, { filename: 'setup_wizard_page.html' }).runInContext(sandbox);
  return sandbox;
}
// A blank zone as the zones page / wizard step 3 gives it: thermocouple i, relay i, the rest as the page's own defaults.
// maxTemp: the zone maximum (limits come in step 6, so a zone is at 0 until then; a kiln that is already set up has one).
export function zoneFor(i, name, maxTemp = 1200) {
  return { name, relay_mask: 1 << i, thermo_mask: 1 << i, tc_type: 3, cal_offset_c: 0, pid_kp: 10, pid_ki: 1, pid_kd: 0, control_mode: 0,
    max_ramp_c_per_hr: 100, sanity_rate_c_per_min: 5, max_temp_c: maxTemp, min_temp_c: -20, heater_window_ms: 0, heater_min_on_ms: 0, heater_min_off_ms: 0, timing_profile: 0 };
}

export function evalIn(ctx, code) { return vm.runInContext(code, ctx); }
