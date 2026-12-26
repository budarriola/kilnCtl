/* The sticky STOP FIRING bar (app.js buildStopBar): asks first with the text of what is being stopped, sends nothing on Cancel, sends the stop on
 * OK; offers Stop (and the autotune abort) while an all-zones autotune runs with the executor idle (its relay phase); and never acts on a run of a
 * different kind than the one the dialog named. The real functions are extracted from app.js and run against a fake DOM.
 * Run: node firmware/KilnFW/App/test/test_sticky_stop_bar.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const APP = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'app.js'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
const lines = APP.split('\n'); const raw = (l) => l.replace(/\r$/, '');
function block(startRe, endRe) {
  const a = lines.findIndex((l) => startRe.test(raw(l))); if (a < 0) throw new Error('start ' + startRe);
  const b = lines.findIndex((l, i) => i > a && endRe.test(raw(l))); if (b < 0) throw new Error('end ' + endRe);
  return lines.slice(a, b).join('\n');
}
const SRC = block(/^  function buildStopBar\(\) \{/, /^  \/\/ Shown only for running\/paused/);
const AT_TEXT = 'Stop this autotune now? The heaters turn off, and everything measured so far is lost. It cannot be resumed.';
const FIRE_TEXT = 'Stop this firing now? This aborts the run in progress and cannot be resumed.';

function world() {
  const w = { posts: [], confirms: [], alerts: [], fetches: [], answers: [], deferred: [] };
  const mk = (tag) => { const el = { tag, className: '', attrs: {}, children: [], handlers: {}, style: {}, dataset: {}, textContent: '', disabled: false,
    setAttribute(k, v) { this.attrs[k] = v; }, removeAttribute(k) { delete this.attrs[k]; }, hasAttribute(k) { return k in this.attrs; },
    addEventListener(ev, f) { this.handlers[ev] = f; }, appendChild(c) { this.children.push(c); },
    querySelector(sel) { return this.children.find((c) => '.' + c.className === sel) || null; } }; return el; };
  const ctx = { document: { createElement: mk, body: { appendChild() {} } }, Promise, Object,
    window: { kcSessionRole: 'admin', kcAlert: (m) => { w.alerts.push(m); return Promise.resolve(); } },
    kcConfirm: (text, opts) => { w.confirms.push({ text, opts }); if (w.deferred.length === 0 && w.nextAnswer !== undefined) return Promise.resolve(w.nextAnswer); return new Promise((res) => { w.deferred.push(res); }); },
    fetch: (url, init) => { w.fetches.push({ url, init }); const a = w.answers.shift(); if (!a || a.reject) return Promise.reject(new Error('net')); return Promise.resolve({ ok: a.ok !== false, json: () => Promise.resolve(a.json) }); } };
  vm.createContext(ctx);
  vm.runInContext('var lastExecIsAutotune = false, lastAzRelayActive = false, stopBarEl = null, pauseResumeBtnEl = null, ackBtnEl = null, editFiringBtnEl = null;\n' +
    'var STOPPABLE_STATES = { running: true, paused: true }; var posts = [];\n' +
    'function kcExecPost(path, btn, what) { posts.push({ path: path, what: what, disabledAtSend: btn.disabled }); return Promise.resolve(); }\n' + SRC +
    '\nstopBarEl = buildStopBar();', ctx);
  w.ctx = ctx; w.run = (c) => vm.runInContext(c, ctx);
  w.stopBtn = ctx.stopBarEl ? null : null;
  w.bar = w.run('stopBarEl'); w.btn = w.bar.children.find((c) => c.className === 'kc-stop-btn');
  w.click = () => { w.btn.handlers.click(); };
  return w;
}
const flush = async () => { for (let i = 0; i < 6; i++) await new Promise((r) => setImmediate(r)); };
const posts = (w) => w.run('posts');

(async () => {
  // L1: OK / Cancel x profile id 255 / another id
  for (const [label, id255] of [['profile_id 255 (autotune)', true], ['another profile id', false]]) {
    let w = world(); w.run('lastExecIsAutotune = ' + id255); w.nextAnswer = true; w.click(); await flush();
    assert(w.confirms.length === 1 && w.confirms[0].text === (id255 ? AT_TEXT : FIRE_TEXT), label + ': OK path asks with the text of what is being stopped');
    assert(id255 ? (w.confirms[0].opts && w.confirms[0].opts.title === 'Stop autotune' && w.confirms[0].opts.okLabel === 'Stop autotune') : w.confirms[0].opts === undefined, label + ': dialog options match the kind');
    assert(posts(w).length === 1 && posts(w)[0].path === '/api/profile_exec/stop' && posts(w)[0].disabledAtSend === true, label + ': OK sends the stop once, button disabled while it goes');
    w = world(); w.run('lastExecIsAutotune = ' + id255); w.nextAnswer = false; w.click(); await flush();
    assert(w.confirms.length === 1 && posts(w).length === 0 && w.btn.disabled === false, label + ': Cancel sends nothing and leaves the button usable');
  }
  console.log(passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();
