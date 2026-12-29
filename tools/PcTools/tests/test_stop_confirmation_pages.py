#!/usr/bin/env python3
"""Every user control that ends a running firing or autotune asks first (window.kcConfirm), and a cancelled
or late answer touches nothing. Executes the REAL functions from main_page.html and zones_page.html under
Node with stubbed kcConfirm/fetch; app.js and the LCD dialog are checked against the real source text.

Skipped (not failed) when Node is missing, for the behavioural cases only."""
from __future__ import annotations

import json
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from _drivers_layout import resolve_driver_file

_ROOT = Path(__file__).resolve().parents[3]
_MAIN = resolve_driver_file(_ROOT, "main_page.html")
_ZONES = resolve_driver_file(_ROOT, "zones_page.html")
_APP = resolve_driver_file(_ROOT, "app.js")
_LCD = resolve_driver_file(_ROOT, "ui_page_home_actions.c")
_NODE = shutil.which("node")

AT_STOP = "Stop this autotune now? The heaters turn off, and everything measured so far is lost. It cannot be resumed."
AT_DISCARD = "Discard this autotune result? It cannot be recovered."

_JS_HEAD = r"""
const fs = require('fs');
const html = fs.readFileSync(process.argv[2], 'utf8');
// Skips one string / template literal / comment / regex literal starting at html[i]; returns the index after it, or -1 if html[i] starts none.
function skipTok(i, prev) {
  const c = html[i], d = html[i + 1];
  if (c === '"' || c === "'") { for (i++; i < html.length; i++) { if (html[i] === '\\') i++; else if (html[i] === c) return i + 1; } return i; }
  if (c === '`') {
    for (i++; i < html.length; i++) {
      if (html[i] === '\\') i++;
      else if (html[i] === '`') return i + 1;
      else if (html[i] === '$' && html[i + 1] === '{') { i = skipBlock(i + 1) - 1; }
    }
    return i;
  }
  if (c === '/' && d === '/') { const e = html.indexOf('\n', i); return e < 0 ? html.length : e; }
  if (c === '/' && d === '*') { const e = html.indexOf('*/', i + 2); return e < 0 ? html.length : e + 2; }
  if (c === '/' && (prev === '' || '(,=:[!&|?{};+-*%<>~^'.indexOf(prev) >= 0 || prev === 'RET')) { // regex literal
    let cls = false;
    for (i++; i < html.length; i++) {
      if (html[i] === '\\') i++;
      else if (html[i] === '[') cls = true;
      else if (html[i] === ']') cls = false;
      else if (html[i] === '/' && !cls) { i++; while (/[a-z]/.test(html[i])) i++; return i; }
      else if (html[i] === '\n') return i;
    }
    return i;
  }
  return -1;
}
// html[i] === '{': index just after the matching '}'.
function skipBlock(i) {
  let depth = 0, prev = '';
  for (; i < html.length;) {
    const t = skipTok(i, prev);
    if (t >= 0) { i = t; prev = 'x'; continue; }
    const c = html[i];
    if (c === '{') depth++;
    else if (c === '}') { depth--; if (depth === 0) return i + 1; }
    if (/\s/.test(c)) { i++; continue; }
    if (/[A-Za-z_$]/.test(c)) { let j = i; while (/[\w$]/.test(html[j])) j++; prev = html.slice(i, j) === 'return' || html.slice(i, j) === 'typeof' ? 'RET' : 'x'; i = j; continue; }
    prev = (c === ')' || c === ']') ? 'x' : c; i++;
  }
  return i;
}
function fn(name) {
  const start = html.indexOf('function ' + name + '(');
  if (start < 0) throw new Error('no function ' + name);
  let i = start, par = 0;
  for (; i < html.length; i++) { const t = skipTok(i, '('); if (t >= 0 && html[i] !== '/') { i = t - 1; continue; } if (html[i] === '{') break; }
  return html.slice(start, skipBlock(i));
}
function stmt(marker) { const s = html.indexOf(marker); if (s < 0) throw new Error('no ' + marker); let i = s; while (i < html.length && html[i] !== ';') { const t = skipTok(i, '='); i = t >= 0 && html[i] !== '/' ? t : i + 1; } return html.slice(s, i + 1); }
const tick = () => new Promise(r => setImmediate(r));
async function settle() { for (let i = 0; i < 8; i++) await tick(); }
"""

_MAIN_CASES = r"""
let rcBusy = false, rcMsg = '', calls = [], confirms = [], answers = [], atStatus = { state: 'relay_cycling' };
const window = { kcConfirm: (m, o) => { confirms.push({ m, o }); return new Promise(r => answers.push(r)); } };
const document = { getElementById: () => ({ getAttribute: () => abortUrl }) };
let abortUrl = '/api/autotune/abort';
function runCardRender() {} function pollAutotune() {} function rcPollSweep() {}
function rcPost(u, b, w) { calls.push(['post', u, b, w]); return Promise.resolve(); }
function fetch(u) { calls.push(['fetch', u]); return Promise.resolve({ ok: true, json: () => Promise.resolve(u.indexOf('current_sweep') >= 0 ? { state: 'running' } : atStatus) }); }
eval(stmt('var RC_AT_STOP_TEXT')); eval(stmt('var RC_AT_DISCARD_TEXT')); eval('var rcAsking = false;');
eval(stmt('var RC_SWEEP_ENDED')); eval(stmt('var RC_GONE_TEXT')); eval('var rcLastAt = null;'); eval(stmt('var rcDiscardAsk')); eval(fn('rcResultKey')); eval('function rcCancelled() { return false; }'); eval(fn('rcAtActive')); eval(fn('rcFetchTimeout')); eval(fn('rcAskConfirm')); eval(fn('runCardDiscard')); eval(fn('rcAbortPost')); eval(fn('runCardAbort')); eval(fn('rcSweepAbort'));
(async () => {
  const out = {};
  // 1: autotune abort asks first; nothing sent while the dialog is open; rcBusy stays free; a second click does not stack
  abortUrl = '/api/autotune/abort';
  runCardAbort(); runCardAbort(); await settle();
  out.dialogs = confirms.length; out.opts = confirms[0].o; out.text = confirms[0].m;
  out.callsWhileOpen = calls.length; out.busyWhileOpen = rcBusy;
  answers[0](false); await settle();
  out.callsAfterCancel = calls.length;
  // 2: OK posts the plain abort straight away (no re-check GET): a run that already ended is reported from the board's reply
  confirms = []; answers = []; calls = []; atStatus = { state: 'done' };
  runCardAbort(); await settle(); answers[0](true); await settle();
  out.endedPosts = calls.filter(c => c[0] === 'post').length; out.endedFetches = calls.filter(c => c[0] === 'fetch').length;
  // 3: OK and still active
  confirms = []; answers = []; calls = []; atStatus = { state: 'stepping' }; rcMsg = '';
  runCardAbort(); await settle(); answers[0](true); await settle();
  out.activePosts = calls.filter(c => c[0] === 'post').map(c => c[1]);
  // 4: after a cancel the control is usable again
  confirms = []; answers = []; calls = [];
  runCardAbort(); await settle(); answers[0](false); await settle(); runCardAbort(); await settle();
  out.reaskAfterCancel = confirms.length; answers[1](false); await settle();
  // 5: sweep abort: no dialog
  confirms = []; answers = []; calls = []; abortUrl = '/api/zones/current_sweep/abort';
  runCardAbort(); await settle();
  out.sweepDialogs = confirms.length; out.sweepPosts = calls.filter(c => c[0] === 'post').map(c => c[1]);
  // 6: discard
  confirms = []; answers = []; calls = []; rcLastAt = atStatus = { state: 'done', method: 'allzones', sample_count: 5, elapsed_s: 9, az_saved_at_s: 0 };
  runCardDiscard(); await settle();
  out.discardOpts = confirms[0].o; out.discardText = confirms[0].m; out.discardCallsOpen = calls.length;
  answers[0](false); await settle(); out.discardCallsCancel = calls.length;
  runCardDiscard(); await settle(); answers[1](true); await settle();
  out.discardPost = calls.filter(c => c[0] === 'post').map(c => [c[1], c[2]]);
  process.stdout.write(JSON.stringify(out));
})();
"""

_ZONES_CASES = r"""
let calls = [], confirms = [], answers = [], atStatus = { state: 'relay_cycling' }, pollN = 0, fails = [];
const window = { kcConfirm: (m, o) => { confirms.push({ m, o }); return new Promise(r => answers.push(r)); } };
function pollAutotune() { pollN++; }
function fetch(u, o) { calls.push([u, o && o.method]); return Promise.resolve({ ok: true, json: () => Promise.resolve(atStatus), text: () => Promise.resolve('') }); }
eval(stmt('var AT_STOP_TEXT')); eval('var atAsking = false;'); eval(stmt('var AT_ENDED_TEXT')); eval(fn('azErrorText')); eval(fn('atAskConfirm')); eval(fn('atAbortFailText')); eval(fn('atConfirmedAbort'));
(async () => {
  const out = {};
  atConfirmedAbort(() => {}); atConfirmedAbort(() => {}); await settle();
  out.dialogs = confirms.length; out.opts = confirms[0].o; out.text = confirms[0].m; out.callsOpen = calls.length;
  answers[0](false); await settle(); out.callsCancel = calls.length;
  confirms = []; answers = []; calls = []; atStatus = { state: 'aborted' };
  atConfirmedAbort(() => {}); await settle(); answers[0](true); await settle();
  out.endedAborts = calls.filter(c => c[1] === 'POST').length;
  confirms = []; answers = []; calls = []; atStatus = { state: 'stepping' };
  atConfirmedAbort(() => {}); await settle(); answers[0](true); await settle();
  out.activeAborts = calls.filter(c => c[1] === 'POST').map(c => c[0]);
  process.stdout.write(JSON.stringify(out));
})();
"""


def _run(html: Path, cases: str, tmp_path: Path) -> dict:
    h = tmp_path / "h.js"
    h.write_text(_JS_HEAD + cases, encoding="utf-8")
    p = subprocess.run([_NODE, str(h), str(html)], capture_output=True, text=True, timeout=60)
    assert p.returncode == 0, p.stderr
    return json.loads(p.stdout)


needs_node = pytest.mark.skipif(_NODE is None, reason="Node.js not available")


@needs_node
def test_dashboard_run_card_abort_and_discard_confirm(tmp_path):
    o = _run(_MAIN, _MAIN_CASES, tmp_path)
    assert o["dialogs"] == 1, "two clicks while the dialog is open must show ONE dialog"
    assert o["text"] == AT_STOP and o["opts"]["okLabel"] == "Stop autotune"
    assert o["callsWhileOpen"] == 0 and o["busyWhileOpen"] is False, "nothing is sent and rcBusy is free while the dialog is open"
    assert o["callsAfterCancel"] == 0, "Cancel does nothing"
    assert o["endedPosts"] == 1 and o["endedFetches"] == 0, "OK posts the plain abort straight away, with no re-check GET"
    assert o["activePosts"] == ["/api/autotune/abort"], "OK with the run still active posts the abort"
    assert o["reaskAfterCancel"] == 2, "after a Cancel the control works again"
    assert o["sweepDialogs"] == 0 and o["sweepPosts"] == ["/api/zones/current_sweep/abort"], "the current-sweep abort stays immediate"
    assert o["discardText"] == AT_DISCARD and o["discardOpts"]["okLabel"] == "Discard"
    assert o["discardCallsOpen"] == 0 and o["discardCallsCancel"] == 0
    assert o["discardPost"] == [["/api/autotune/abort", "dismiss=1"]]


@needs_node
def test_zones_page_autotune_abort_confirms_and_rechecks(tmp_path):
    o = _run(_ZONES, _ZONES_CASES, tmp_path)
    assert o["dialogs"] == 1 and o["text"] == AT_STOP and o["opts"]["okLabel"] == "Stop autotune"
    assert o["callsOpen"] == 0 and o["callsCancel"] == 0
    assert o["endedAborts"] == 1, "OK posts the plain abort straight away (no re-check): the board treats it as a no-op when nothing runs"
    assert o["activeAborts"] == ["/api/autotune/abort"]


def test_zones_page_buttons_go_through_the_confirm_helpers():
    h = _ZONES.read_text(encoding="utf-8")
    for btn in ("azAbortBtn",):
        m = re.search(r"getElementById\('%s'\)\.addEventListener\('click', function \(\) \{(.*?)\n\}\);" % btn, h, re.S)
        assert m and "atConfirmedAbort(" in m.group(1) and "fetch(" not in m.group(1), btn
    m = re.search(r"getElementById\('azDiscardBtn'\)\.addEventListener\('click', function \(\) \{(.*?)\n\}\);", h, re.S)
    assert m and "atAskConfirm(" in m.group(1) and "fetch(" not in m.group(1) and "okLabel: 'Discard'" in m.group(1)
    assert "window.confirm" not in h


def test_sticky_stop_bar_names_an_autotune():
    a = _APP.read_text(encoding="utf-8")
    assert "Number(st.profile_id) === 255" in a and "profile_name === 'autotune'" not in a
    assert AT_STOP in a and "okLabel: 'Stop autotune'" in a
    assert "Stop this firing now?" in a


def test_lcd_stop_dialog_names_an_autotune():
    c = _LCD.read_text(encoding="utf-8")
    assert "const bool at = live ? (live_id == PROFILE_EXEC_AT_PROFILE_ID) : autotune_engine_allzones_active();" in c and "const bool at = autotune_engine_is_active()" not in c and "at ? \"Stop this autotune now?" in c
    assert "Stop this autotune now? The heaters turn off and everything measured so far" in c
    assert "Stop this firing now?" in c
