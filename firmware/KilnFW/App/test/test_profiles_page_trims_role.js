/* Node-only test: profiles_page.html re-renders the admin-only "Clear trims" button when the
 * session role arrives after the first render (app.js fires kc-admin-role). */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'profiles_page.html'), 'utf8');
let fails = 0;
function assert(c, m) { if (!c) { fails++; console.log('FAIL: ' + m); } else { console.log('ok: ' + m); } }

const m = /function renderTrimsRow\(\) \{[\s\S]*?\r?\n\}\r?\n/.exec(SRC);
assert(!!m, 'renderTrimsRow found');
const els = {};
const el = (id) => els[id] || (els[id] = { style: {}, textContent: '', disabled: false });
const listeners = {};
const win = { kcSessionRole: undefined, addEventListener: (n, f) => { listeners[n] = f; } };
const ctx = { window: win, document: { getElementById: el }, editingTrims: { zone_trim_c: [0, 6, 0], trim_seg: 2 }, clearTrimsPending: false, zones: [], trimsText: () => 'zone 2 +6' };
vm.createContext(ctx);
vm.runInContext(m[0], ctx);
// Evaluate the real registration line(s) from the page against the same context.
const reg = /window\.addEventListener\('kc-admin-role', function \(\) \{ renderTrimsRow\(\); \}\);/.exec(SRC);
assert(!!reg, 'page registers a kc-admin-role listener that calls renderTrimsRow');
if (reg) vm.runInContext(reg[0], ctx);
vm.runInContext('renderTrimsRow()', ctx);
assert(el('trimsRow').style.display === '' && el('clearTrimsBtn').style.display === 'none', 'first render with unknown role: row shown, no button');
win.kcSessionRole = 'admin';
assert(typeof listeners['kc-admin-role'] === 'function', 'listener installed');
if (listeners['kc-admin-role']) listeners['kc-admin-role']();
assert(el('clearTrimsBtn').style.display === '', 'role arrives late (admin): button appears without another redraw');
process.exit(fails ? 1 : 0);
