#!/usr/bin/env python3
"""Dashboard PID popup (main_page.html): the live "Actual" reading uses the zone's own thermocouple (thermo_mask, J7 included),
a run is recognised from the run state and zone_mask (/api/profile_exec zones carry no "active" field), Apply is disabled while a
firing or autotune runs or is paused, the outdated "takes effect immediately" text and the dead bumpless-hazard code are gone, and
a visible PID button replaces the hidden long press. Runs the REAL functions under Node."""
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
_NODE = shutil.which("node")

_JS = r"""
const fs = require('fs');
const html = fs.readFileSync(process.argv[2], 'utf8');
function fn(name) {
  const start = html.indexOf('function ' + name + '(');
  if (start < 0) throw new Error('no function ' + name);
  let depth = 0, i = html.indexOf('{', start);
  for (; i < html.length; i++) {
    if (html[i] === '{') depth++;
    else if (html[i] === '}') { depth--; if (depth === 0) { i++; break; } }
  }
  return html.slice(start, i);
}
const els = {};
function mk(id) { return els[id] = { id, disabled: false, style: {}, innerHTML: '' }; }
mk('pidPopupLive'); mk('pidPopupApplyBtn'); mk('pidPopupRunNote');
const document = { getElementById: (id) => els[id] || null };
const window = { kcUnit: { fmt: (c) => c.toFixed(1) + 'C', get: () => 'c', label: () => 'C' } };
let zonesCache = { zones: [{ thermo_mask: 1 }, { thermo_mask: 4 }, { thermo_mask: 8 }] };
let lastChannelsData = { safety_temp_c: 321, channels: [
  { channel: 0, valid: true, temp_c: 100 }, { channel: 1, valid: true, temp_c: 111 }, { channel: 2, valid: true, temp_c: 222 } ] };
let lastExecStatus = null, lastAutotuneStatus = null, pidPopupZone = null, pidPopupApplying = false;
function zoneLagC() { return 0; }
function zoneName(i) { return 'Zone ' + (i + 1); }
function fmtDeltaC(c) { return (c >= 0 ? '+' : '') + c.toFixed(1); }
eval(fn('isFiringActive')); eval(fn('isAutotuneActive')); eval(fn('rcAtActive'));
eval(fn('pidPopupActualText')); eval(fn('pidPopupRunActive')); eval(fn('pidPopupZoneInRun'));
eval(fn('refreshPidPopupLive')); eval(fn('updatePidPopupApplyState')); eval(fn('pidButtonHtml'));
const out = {};
function live(zi) { pidPopupZone = zi; els.pidPopupLive.innerHTML = ''; refreshPidPopupLive(); return els.pidPopupLive.innerHTML; }
out.idle = [0, 1, 2].map(live);
out.idleApply = els.pidPopupApplyBtn.disabled; out.idleNote = els.pidPopupRunNote.style.display;
// a running firing driving zones 1 and 2 (bits 0b110) with NO "active" field on the zone entries
lastExecStatus = { state: 'running', zone_mask: 6, target_c: 900, zones: [
  { zone: 1, actual_c: 880, actual_valid: true, duty: 0.5 }, { zone: 2, actual_c: 700, actual_valid: true, duty: 0.25 } ] };
out.running = [0, 1, 2].map(live);
out.runApply = els.pidPopupApplyBtn.disabled; out.runNote = els.pidPopupRunNote.style.display;
lastExecStatus = Object.assign({}, lastExecStatus, { state: 'paused' }); live(1);
out.pausedApply = els.pidPopupApplyBtn.disabled;
// autotune with the executor idle (single zone) also blocks Apply
lastExecStatus = { state: 'idle', zone_mask: 0, zones: [] }; lastAutotuneStatus = { state: 'relay_cycling' }; live(0);
out.atApply = els.pidPopupApplyBtn.disabled;
// M1: the relay phase of an all-zones autotune reports state "allzones" with the executor idle: Apply blocked, own live text
lastAutotuneStatus = { state: 'allzones', method: 'allzones' }; out.azLive = live(0); out.azApply = els.pidPopupApplyBtn.disabled; out.azNote = els.pidPopupRunNote.style.display;
lastAutotuneStatus = { state: 'done' }; live(0); out.afterAtApply = els.pidPopupApplyBtn.disabled;
pidPopupApplying = true; lastAutotuneStatus = null; els.pidPopupApplyBtn.disabled = true; live(0); out.applyingStaysDisabled = els.pidPopupApplyBtn.disabled;
out.btn = pidButtonHtml(2);
out.btnNull = pidButtonHtml(null);
process.stdout.write(JSON.stringify(out));
"""

needs_node = pytest.mark.skipif(_NODE is None, reason="Node.js not available")


@needs_node
def test_pid_popup_live_line_run_state_and_apply(tmp_path):
    h = tmp_path / "h.js"
    h.write_text(_JS, encoding="utf-8")
    p = subprocess.run([_NODE, str(h), str(_MAIN)], capture_output=True, text=True, timeout=60)
    assert p.returncode == 0, p.stderr
    o = json.loads(p.stdout)
    # zone 1 sits on MAX31856 channel 2 (thermo_mask 4): its reading is channel 2's (222), not channel 1's (111)
    assert "222.0C" in o["idle"][1] and "111.0C" not in o["idle"][1]
    assert "100.0C" in o["idle"][0]
    assert "321.0C" in o["idle"][2], "a J7 zone (thermo_mask 8, no channel row) reads safety_temp_c"
    assert all("nothing to compare against" in t for t in o["idle"])
    assert o["idleApply"] is False and o["idleNote"] == "none"
    # running run: zones 1 and 2 are in zone_mask (no "active" field is sent), zone 0 is not
    assert "nothing to compare against" in o["running"][0]
    assert "target 900.0C" in o["running"][1] and "Controller error -20.0" in o["running"][1] and "duty 0.500" in o["running"][1]
    assert "700.0C" in o["running"][2] and "duty 0.250" in o["running"][2], "J7 zone reads the run's per-zone value"
    assert o["runApply"] is True and o["runNote"] == "", "Apply is disabled and the reason shown while a firing runs"
    assert o["pausedApply"] is True, "paused counts as active"
    assert o["atApply"] is True, "an autotune with an idle executor also blocks Apply"
    assert o["azApply"] is True and o["azNote"] == "", "M1: state allzones with an idle executor blocks Apply"
    assert "100.0C" in o["azLive"] and "autotune running, no setpoint for this zone right now" in o["azLive"] and "no firing running" not in o["azLive"]
    assert o["afterAtApply"] is False, "a finished autotune does not"
    assert o["applyingStaysDisabled"] is True
    assert 'data-zone="2"' in o["btn"] and ">PID<" in o["btn"] and o["btnNull"] == ""


def test_pid_popup_text_and_dead_code_and_button():
    h = _MAIN.read_text(encoding="utf-8")
    assert "take effect immediately" not in h and "including on a running firing" not in h
    assert "can be changed after the run" in h
    for dead in ("attachLongPress", "pidPopupBumpless", "updatePidPopupBumplessWarning", "LONGPRESS_MS"):
        assert dead not in h, dead
    assert "zst.active" not in h
    # both zone-card builders (MAX31856 channel cards and the J7 rows) carry the button; one delegated listener opens the popup
    assert h.count("+ pidButtonHtml(zi) +") == 2
    assert re.search(r"getElementById\('channels'\)\.addEventListener\('click', pidBtnClick\)", h)
    assert re.search(r"function pidBtnClick\(e\) \{[\s\S]{0,300}openPidPopupOrLogin\(Number\(", h)
    css = re.search(r"\.pid-btn \{([^}]*)\}", h)
    assert css and "min-height: 44px" in css.group(1) and "min-width: 44px" in css.group(1)
