/* commissioning_shared.js -- extracted 2026-09-08 (SETUP_WIZARD.md step
 * 8, "safety processor" step). Owner decision: embed the wizard's own
 * safety-processor step inline rather than linking out, but REUSE the
 * existing write path and its confirm_commit_landed() read-back rather than
 * writing a second implementation of confirm-and-verify. This file is the
 * "if you find yourself copying confirm-and-verify logic, extract and share
 * it instead" outcome: it holds the three pieces of client-side logic that
 * both safety_commissioning_page.html and setup_wizard_page.html's step 7
 * need identically --
 *
 *   kcCommissioningCheckBusy()          -- mirrors mcp_server_safety.py's
 *     _profile_or_autotune_running() refusal (a firing/autotune in progress
 *     is not a safe time to change safety-guard commissioning out from under
 *     it). NEVER rejects on a failed fetch -- the Pico's own ARMED refusal at
 *     COMMIT_CONFIG remains the real backstop either way.
 *
 *   kcCommissioningFindCriticalChanges(latestParams, criticalIds, bodyPairs)
 *     -- returns the subset of `bodyPairs` (an about-to-be-POSTed
 *     [{id,value}] array) whose id is in `criticalIds` AND whose value
 *     actually differs from what `latestParams` (the last GET's params[]
 *     array) last reported. Each entry carries old/new as display strings.
 *
 *   kcCommissioningCommitAndVerify(bodyPairs, criticalChanges, opts) --
 *     POSTs id=/value= pairs + commit=1 to /api/safety/commissioning,
 *     distinguishes a REJECTED commit (HTTP 200, body {ok:false,...} --
 *     res.ok alone is never enough) from a real success, and for any
 *     critical change does this page's OWN second, independent read-back
 *     (re-fetching GET /api/safety/commissioning fresh) on top of the
 *     server's own confirm_commit_landed() -- failing LOUDLY, naming the
 *     field, if the two ever disagree. `opts.confirmFn` defaults to
 *     app.js's themed window.kcConfirm (never the native window.confirm --
 *     tools/check_no_native_dialogs_in_ui.ps1); it may return a bool or a
 *     Promise of one. `opts.namePrefix` customises the confirm dialog text.
 *     Resolves to {ok, message} -- never throws for an ordinary rejection.
 *
 * RETROFITTED 2026-09-08 (review 5d03f8c2): safety_commissioning_page.html
 * now consumes these three exports too (loads this file via
 * <script src="/commissioning_shared.js">, same as setup_wizard_page.html;
 * both are served from the one shared httpd handle -- see
 * wifi_provision_http.c's commissioning_shared_js_uri, registered once for
 * the whole server). Its local findCriticalChanges()/
 * checkFiringOrAutotuneRunning()/commit-and-read-back copy is gone. Where
 * the two implementations had drifted (the empty-criticalChanges success
 * message wrongly claimed "confirmed by read-back" here when the safety
 * page correctly said plain "Committed."; the confirm-dialog wording and the
 * MAX31856-caveat wording differed cosmetically), the ORIGINAL,
 * longer-standing safety-page behaviour won: the "Committed." bug is fixed
 * here (so setup_wizard_page.html's step 7 gets the same fix), and the
 * safety-specific wording is now this function's default with the wizard's
 * differently-scoped writes (abs_max_temp_c/ct_installed/ct_topology, not
 * only tc_type/tc_offset_c) overriding via opts.confirmPrefix as before.
 * check_no_duplicate_commissioning_impl.ps1 fails the build if a second
 * confirm-and-read-back implementation reappears in any served page.
 *
 * Domain-specific checks that are
 * NOT generic (checkTcMaxContradiction's tc_type/abs_max_temp_c
 * relationship, the guided flow's own field set) stay local to each page,
 * since sharing those would mean generating one from the other across two
 * different UI shapes -- out of proportion to the risk, same call this
 * codebase already made for TC_MAX_C_BY_TYPE's two sources of truth.
 *
 * EXTENDED 2026-09-08 (setup wizard confirmation drift, docs/audits/
 * setup_wizard_review_2026-09-08.md) with kcConfirmConsequentialChange(),
 * a fourth export alongside the three above -- NOT a fourth bespoke
 * implementation. Steps 4 and 6 of the wizard write ZONE config
 * (/api/zones, the ESP's own store) rather than the Pico's
 * /api/safety/commissioning, so kcCommissioningCommitAndVerify() itself
 * doesn't fit them directly: there is no analogous "independent read-back
 * of the Pico" step for an ESP-only write, because unlike a Pico commit,
 * submitZonesConfig() has never had its own read-back verification at
 * ANY of the four steps that already call it (2, 4, 5, 6) -- adding one
 * only for 4/6 now would be a new, narrower inconsistency, not a fix of
 * this one, and touching submitZonesConfig()'s contract is out of scope
 * for a confirmation-drift fix. What DOES generalise is the confirm
 * dialog + busy-refusal shape itself (checkBusy(), named old->new lines,
 * a confirm prompt, cancel means nothing is sent) -- that part is shared
 * here so steps 4 and 6 use the same wording/structure/busy-check as step
 * 7 rather than growing their own.
 */
(function (global) {
  'use strict';

  function checkBusy() {
    return Promise.all([
      fetch('/api/profile_exec').then(function (r) { return r.json(); }).catch(function () { return null; }),
      fetch('/api/autotune').then(function (r) { return r.json(); }).catch(function () { return null; }),
    ]).then(function (results) {
      var exec = results[0], at = results[1];
      if (exec && exec.state === 'running') {
        return 'a profile is currently firing (state: running)';
      }
      if (exec && exec.state === 'paused') {
        return 'a profile is currently paused mid-firing (state: paused)';
      }
      if (at && at.state && ['idle', 'done', 'aborted'].indexOf(at.state) === -1) {
        return 'an autotune run is currently in progress (state: ' + at.state + ')';
      }
      return null;
    });
  }

  function findCriticalChanges(latestParams, criticalIds, bodyPairs, enumLabelFor) {
    var out = [];
    var paramsById = {};
    (latestParams || []).forEach(function (p) { paramsById[p.id] = p; });
    (criticalIds || []).forEach(function (id) {
      var pair = (bodyPairs || []).filter(function (b) { return b.id === id; })[0];
      if (!pair) return;
      var oldP = paramsById[id];
      var oldDisplay = (oldP && oldP.set) ? String(oldP.value) : '(unset)';
      var newDisplay = String(pair.value);
      if (typeof enumLabelFor === 'function') {
        oldDisplay = enumLabelFor(id, oldDisplay) || oldDisplay;
        newDisplay = enumLabelFor(id, newDisplay) || newDisplay;
      }
      if (oldDisplay === newDisplay) return;
      out.push({ id: id, name: pair.name || ('id ' + id), oldDisplay: oldDisplay, newDisplay: newDisplay });
    });
    return out;
  }

  function commitAndVerify(bodyPairs, criticalChanges, opts) {
    opts = opts || {};
    var confirmFn = opts.confirmFn || global.kcConfirm;
    var setMsg = opts.setMsg || function () {};
    // 2026-09-08 retrofit (5d03f8c2): safety_commissioning_page.html's
    // longer-standing wording differs from this module's own defaults in a
    // few places (the confirm dialog's closing sentence, the busy-refusal's
    // description of what is unsafe, the verified-success caveat about the
    // MAX31856 chip). Preferring the original everywhere would mean this
    // module speaking as if every caller only ever writes tc_type/tc_offset_c,
    // which is not true for setup_wizard_page.html's step 7 (writes
    // abs_max_temp_c/ct_installed/ct_topology too) -- so the ORIGINAL text
    // stays the default (this function's oldest, proven-on-hardware caller),
    // and callers with a narrower or differently-worded claim override via
    // opts instead of this module silently drifting from either.
    /* WIZ-B: a caller that talks to people without a technical background passes opts.texts to replace the wording of the
     * messages below (staging, verifying, checking, cancelled, refused(busy), ok(changes), mismatch(names)); a missing entry keeps the default. */
    var tx = opts.texts || {};
    var confirmSuffix = opts.confirmSuffix ||
      '\n\nA wrong value here silently misreads temperature. Continue?';
    var busyAction = opts.busyAction ||
      'changing the safety thermocouple configuration mid-run is not safe';
    var verifyCaveat = opts.verifyCaveat ||
      ' (this could not independently confirm the thermocouple sensor chip itself accepted the ' +
      'type -- only that the safety processor\'s config record now holds it).';

    function doPost() {
      var body = bodyPairs.map(function (p) {
        return 'id=' + encodeURIComponent(p.id) + '&value=' + encodeURIComponent(p.value);
      });
      body.push('commit=1');
      setMsg(tx.staging || 'Staging and committing…');
      return fetch('/api/safety/commissioning', {
        method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: body.join('&'),
      }).then(function (r) {
        return r.json().catch(function () { return {}; }).then(function (j) { return { httpOk: r.ok, j: j }; });
      }).then(function (res) {
        // A REJECTED commit is HTTP 200 with {"ok":false,"reason":...} --
        // res.httpOk alone never distinguishes an ARMED refusal, a
        // RANGE/CONTRADICTION rejection, or a confirm_commit_landed()
        // read-back failure from a real success.
        if (!res.httpOk || !res.j || res.j.ok !== true) {
          var reason = (res.j && res.j.field ? res.j.field + ' -- ' : '') +
            ((res.j && (res.j.reason || res.j.error)) || 'commit failed');
          return { ok: false, posted: false, message: (tx.rejected || 'Rejected: ') + reason, armed: /ARMED/i.test(reason) };
        }
        if (!criticalChanges || !criticalChanges.length) {
          // No critical field was actually changed by this save, so no
          // independent read-back was needed or performed -- do not claim
          // one happened. (2026-09-08: this branch used to say "Committed
          // and confirmed by read-back." unconditionally, which was simply
          // false whenever criticalChanges was empty -- caught comparing
          // against safety_commissioning_page.html's longer-standing
          // behaviour, which only ever said "Committed." here.)
          return { ok: true, posted: true, message: 'Committed.' };
        }
        // The server's own confirm_commit_landed() already forced a live
        // read-back before reporting {"ok":true}. This is this page's OWN,
        // second, independent confirmation of that guarantee: re-fetch
        // fresh and check the exact fields this save changed read back as
        // what was sent, failing loudly -- naming the field -- on mismatch.
        setMsg(tx.verifying || 'Committed. Verifying read-back…');
        return fetch('/api/safety/commissioning').then(function (r) { return r.json(); }).then(function (fresh) {
          var freshById = {};
          (fresh.params || []).forEach(function (p) { freshById[p.id] = p; });
          var bad = criticalChanges.filter(function (c) {
            var p = freshById[c.id];
            var pair = bodyPairs.filter(function (b) { return b.id === c.id; })[0];
            /* the board prints 6 digits, or 9 when 6 do not read back to the same float: a value typed in F (22.2222222222)
               reads back as 22.2222 or 22.2222214 (its float32). Both are the value that was sent. */
            var near = function (a, b) { return Math.abs(a - b) <= 1e-6 * Math.max(1, Math.abs(b)); };
            return !p || !p.set || !(String(p.value) === String(pair.value) ||
              Number(p.value) === Number(Number(pair.value).toPrecision(6)) ||
              near(Number(p.value), Math.fround(Number(pair.value))));
          });
          if (bad.length) {
            return {
              ok: false,
              posted: true,
              message: typeof tx.mismatch === 'function' ? tx.mismatch(bad.map(function (b) { return b.name; })) :
                'FAILED: the safety processor reported success, but a fresh read of ' +
                bad.map(function (b) { return b.name; }).join(', ') +
                ' does NOT match what was just written -- treat the write as NOT confirmed. Reload ' +
                'this page and re-check before firing.',
            };
          }
          return {
            ok: true,
            posted: true,
            message: typeof tx.ok === 'function' ? tx.ok(criticalChanges) : 'Committed and confirmed by read-back: ' +
              criticalChanges.map(function (c) { return c.name + '=' + c.newDisplay; }).join(', ') +
              verifyCaveat,
          };
        }).catch(function () {
          return { ok: false, message: tx.verifyFetchFailed || ('Committed, but this page\'s own re-verification fetch failed -- ' +
            'reload to confirm before firing.') };
        });
      });
    }

    if (!criticalChanges || !criticalChanges.length) {
      return doPost();
    }
    setMsg(tx.checking || 'Checking it is safe to write the safety processor\'s flash…');
    return checkBusy().then(function (busyReason) {
      if (busyReason) {
        return { ok: false, posted: false, message: typeof tx.refused === 'function' ? tx.refused(busyReason) : 'Refused: ' + busyReason + ' -- ' + busyAction +
          '. Stop it first, then retry.' };
      }
      /* opts.lineFor(c) gives a line in plain words ('' = leave this change out of the box); default: name, old, new. */
      var lines = criticalChanges.map(function (c) {
        return typeof opts.lineFor === 'function' ? opts.lineFor(c) : (c.name + ': ' + c.oldDisplay + ' -> ' + c.newDisplay);
      }).filter(function (l) { return l !== ''; });
      return Promise.resolve(confirmFn(
        (opts.confirmPrefix ||
          'This WRITES THE SAFETY PROCESSOR\'S (RP2040) FLASH and changes how its independent ' +
          'over-temperature protection interprets its own thermocouple:') +
        '\n\n' + lines.concat(opts.extraLines || []).join('\n') + confirmSuffix
      )).then(function (confirmed) {
        if (!confirmed) {
          return { ok: false, posted: false, message: tx.cancelled || 'Cancelled -- nothing was written.' };
        }
        return doPost();
      });
    });
  }

  // Generic confirm-before-write, shared by any step that changes a
  // consequence-bearing setting but does NOT go through the Pico commit
  // path above (see the file-header note for why this is a sibling, not
  // a copy). Resolves to true only if the operator confirmed (or there
  // was nothing to confirm); false for "busy, refused" or "cancelled" --
  // callers must treat false as "do not write, and put the UI back the
  // way it was," never merely "don't advance."
  function confirmConsequentialChange(lines, opts) {
    opts = opts || {};
    var confirmFn = opts.confirmFn || global.kcConfirm;
    if (!lines || !lines.length) return Promise.resolve(true);

    function ask() {
      return Promise.resolve(confirmFn(
        (opts.confirmPrefix || 'Confirm this change:') + '\n\n' + lines.join('\n') +
        (opts.confirmSuffix || '')
      )).then(function (ok) { return !!ok; });
    }

    if (opts.skipBusyCheck) return ask();

    return checkBusy().then(function (busyReason) {
      if (busyReason) {
        if (typeof opts.onBusy === 'function') {
          opts.onBusy('Refused: ' + busyReason + ' -- changing this setting mid-run is not safe. ' +
            'Stop it first, then retry.');
        }
        return false;
      }
      return ask();
    });
  }

  /* The hottest value each thermocouple type can report, Celsius, by the chip's type code (MAX31856_TC_TYPE_* order:
   * B E J K N R S T). ONE table for every page that checks a maximum temperature against a type (this wizard and
   * safety_commissioning_page.html). Type K ends at 1372 C (a stored 1355 C limit is valid). SaftyFW's
   * max31856_tc_range_policy.c holds the same eight numbers, host-tested, and is what S5 enforces; type B is 1798 here
   * against 1820 there (different datasheet pages): the lower, stricter number, because this is only a pre-check whose
   * one failure mode is refusing a value the safety processor would have accepted. */
  global.kcTcMaxC = {
    0: 1798, // Type B, TTC 95..1798 C
    1: 1000, // Type E, TTC -200..1000 C
    2: 1200, // Type J, TTC -210..1200 C
    3: 1372, // Type K, TTC -200..1372 C
    4: 1300, // Type N, TTC -200..1300 C
    5: 1768, // Type R, TTC -50..1768 C
    6: 1768, // Type S, TTC -50..1768 C
    7: 400,  // Type T, TTC -200..400 C
  };
  global.kcCommissioningCheckBusy = checkBusy;
  global.kcCommissioningFindCriticalChanges = findCriticalChanges;
  global.kcCommissioningCommitAndVerify = commitAndVerify;
  global.kcConfirmConsequentialChange = confirmConsequentialChange;
  /* ---- Guided CT calibration (POST/GET /api/safety/commissioning/ct_guided_cal) ----
   * Shared by the setup wizard (ch fixed per CT, relay resolved from the committed ct_channel_map)
   * and /settings/zones (zone given, relay resolved from relay_mask + ct_mask). The firmware owns every
   * safety rule (admin, gates, on-time cap, de-energize before commit); this is only the operator UI.
   * cgcView() is pure so the flow states, live rows and wrong-channel flag are unit-testable. */
  var CGC_BUSY = { sampling_off: 1, energized: 1, sampling_on: 1, await_amps: 1, confirm: 1, settling: 1, committing: 1 };
  var CGC_AMPS_OK = { sampling_off: 1, energized: 1, sampling_on: 1, await_amps: 1, confirm: 1 };
  function cgcFmt(v, d) { return (typeof v === 'number' && isFinite(v)) ? v.toFixed(d) : 'n/a'; }

  var CGC_SETTLE_S = 10; /* mirrors CGC_ENERGIZED_SETTLE_MS: min energized time before the ON window */
  /* extra: { energizedForS (seconds energized as seen by this UI) } */
  function cgcView(st, ch, extra) {
    extra = extra || {};
    var v = { phase: 'idle', active: false, canStart: true, canAmps: false, canCancel: false,
              energized: false, wrong: false, wrongCh: -1, rows: [], text: '', reason: '', result: null };
    if (!st || st.ok === false) {
      v.text = (st && st.reason) ? st.reason : 'status unavailable';
      return v;
    }
    if (st.mode && st.mode !== 'channel') {
      /* A CT setup run (setup wizard) owns the route: busy-foreign. Never cancel it or render its results from here. */
      var ccPh = String(st.state || 'idle');
      if (CC_ACTIVE[ccPh]) {
        v.phase = 'busy'; v.canStart = false; v.foreign = true;
        v.text = 'CT setup is running in the setup wizard. Finish or cancel it there.';
      } else {
        v.text = 'Not running.';
      }
      return v;
    }
    v.phase = String(st.state || 'idle');
    v.active = !!CGC_BUSY[v.phase];
    v.energized = !!st.energized;
    v.canStart = !v.active;
    v.canAmps = !!CGC_AMPS_OK[v.phase];
    v.canConfirm = v.phase === 'confirm';
    v.canCancel = v.active;
    v.reason = String(st.reason || '');
    var live = st.live_a || [], mv = st.live_mv || [];
    var best = -1, bestA = 0;
    for (var c = 0; c < 3; c++) {
      var a = typeof live[c] === 'number' ? Math.abs(live[c]) : 0;
      if (a > bestA) { bestA = a; best = c; }
      v.rows.push({ ch: c, mv: mv[c], a: live[c], expected: c === ch, flag: false });
    }
    var own = (typeof live[ch] === 'number') ? Math.abs(live[ch]) : 0;
    /* live_a is already amps through each channel's COMMITTED k_ct (never raw mV across channels). An
     * uncalibrated own channel reads 0 A, which cannot be compared: no flag, just a hint. */
    v.ownUncalibrated = v.energized && own === 0;
    /* Another channel carrying half or more of what this one shows is already a mis-map suspect (the old 2x rule
     * missed a CT at ~1x I_ref next to an own CT reading 10 mV). */
    if (v.energized && !v.ownUncalibrated && best >= 0 && best !== ch && bestA > 0.2 && bestA >= 0.5 * own) {
      v.wrong = true;
      v.wrongCh = best;
      v.rows[best].flag = true;
    }
    /* Own CT uncalibrated (reads 0 A): compare raw mV rises instead; another CT far above this one is suspect. */
    if (v.energized && v.ownUncalibrated) {
      var ownMv = typeof mv[ch] === 'number' ? mv[ch] : 0, bm = -1, bmv = 0;
      for (var m = 0; m < 3; m++) {
        if (m !== ch && typeof mv[m] === 'number' && mv[m] - ownMv > bmv) { bmv = mv[m] - ownMv; bm = m; }
      }
      if (bm >= 0 && bmv > 30 && mv[bm] >= 2 * Math.max(ownMv, 1)) {
        v.wrong = true; v.wrongCh = bm; v.rows[bm].flag = true;
      }
    }
    if (st.dominant_ch >= 0 && st.dominant_ch !== ch && /wrong/.test(v.reason)) {
      v.wrong = true;
      v.wrongCh = st.dominant_ch;
      v.rows[st.dominant_ch].flag = true;
    }
    if ((v.phase === 'done' || v.phase === 'confirm') && typeof st.new_a_fs === 'number') {
      v.result = { oldAfs: st.old_a_fs, newAfs: st.new_a_fs, oldZero: st.old_zero_mv, newZero: st.new_zero_mv,
                   errPct: st.old_err_pct, changePct: st.change_pct, iRef: st.i_ref_a };
    }
    var T = { idle: 'Not running.', sampling_off: 'Measuring the CT with the heater off...',
      energized: 'Heater ON for ' + CGC_SETTLE_S + ' s. Read the current on your clamp meter now and type it below.',
      sampling_on: 'Measuring with the heater on...',
      await_amps: 'Heater is OFF. Enter the current your clamp meter showed while the heater was on.',
      confirm: 'Heater is OFF. Check the old and new values below and press Confirm to save them (nothing is written until you do), or Cancel. You can still change the clamp meter reading below.',
      settling: 'Heater turned OFF. Waiting for the safety processor...',
      committing: 'Saving the calibration...', done: 'Calibration saved.', failed: 'Failed: ' + v.reason,
      cancelled: 'Cancelled. Heater is off.' };
    v.text = T[v.phase] || v.phase;
    v.settleLeftS = 0;
    if (v.phase === 'energized' && typeof extra.energizedForS === 'number') {
      v.settleLeftS = Math.max(0, Math.ceil(CGC_SETTLE_S - extra.energizedForS));
      v.text = 'Heater ON for ' + CGC_SETTLE_S + ' s (' + v.settleLeftS + ' s left). Read the current on your clamp meter now and type it below.';
    }
    return v;
  }

  /* The firmware's refusal strings are terse; say what the operator can actually do. */
  function cgcExplain(reason) {
    var r = String(reason || '');
    if (/no committed relay mapping|per-relay CT channel mapping/.test(r)) {
      return 'this CT channel has no committed relay mapping. Set and commit the per-relay CT channel mapping in ' +
             'setup step 8, then retry.';
    }
    if (/summed CT topology/.test(r)) {
      return 'guided calibration is not supported with summed CT topology: one shared CT channel cannot be tied to a ' +
             'single relay. Use per-zone topology, or enter A_fs by hand.';
    }
    return r;
  }

  function cgcResultText(r, ch) {
    if (!r) return '';
    var s = 'CT ' + ch + ': A_fs ' + cgcFmt(r.oldAfs, 2) + ' -> ' + cgcFmt(r.newAfs, 2) +
            ', zero ' + cgcFmt(r.oldZero, 1) + ' -> ' + cgcFmt(r.newZero, 1) + ' mV.';
    if (typeof r.changePct === 'number') s += ' Change vs old: ' + (r.changePct >= 0 ? '+' : '') + r.changePct.toFixed(1) + '%.';
    if (typeof r.errPct === 'number') s += ' The old calibration read ' + (r.errPct >= 0 ? '+' : '') + r.errPct.toFixed(1) + '% off.';
    return s;
  }

  function cgcPost(fetchFn, body) {
    return fetchFn('/api/safety/commissioning/ct_guided_cal', {
      method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: body
    }).then(function (r) { return r.json().catch(function () { return { ok: false, reason: 'bad response' }; }); });
  }

  /* opts: { ch, zone (optional), fetchFn, setTimer, clearTimer, pollMs } */
  function cgcMount(el, opts) {
    var fetchFn = opts.fetchFn || global.fetch.bind(global);
    var setT = opts.setTimer || global.setInterval, clrT = opts.clearTimer || global.clearInterval;
    var ch = opts.ch, last = null, timer = null, msg = '', energizedAt = null, received = null, token = null;
    function visible() { return !(global.document && global.document.visibilityState === 'hidden'); }
    var nowFn = opts.nowFn || function () { return Date.now(); };
    el.innerHTML = '<div class="cgc-text hint"></div><table class="cgc-rows"></table><div class="cgc-result hint"></div>' +
      '<label>Clamp meter reading (A) <input type="number" step="any" min="0.05" class="cgc-amps" disabled></label> ' +
      '<button type="button" class="cgc-confirm" disabled>Confirm and save</button> ' +
      '<button type="button" class="cgc-start">Start guided calibration</button> ' +
      '<button type="button" class="cgc-cancel" disabled>Cancel</button>';
    function q(c) { return el.querySelector(c); }
    function draw() {
      var en = last && last.energized;
      if (en && energizedAt === null) energizedAt = nowFn();
      if (!en) { energizedAt = null; }
      var v = cgcView(last, ch, { energizedForS: energizedAt === null ? undefined : (nowFn() - energizedAt) / 1000 });
      if (v.phase === 'idle' || v.phase === 'done' || v.phase === 'failed' || v.phase === 'cancelled') received = null;
      var t = msg || v.text;
      if (received !== null && !msg && v.canAmps) t += ' Reading received: ' + received + ' A.';
      if (v.wrong) t += ' WRONG CHANNEL: the current shows on CT ' + v.wrongCh + ', not CT ' + ch + '.';
      if (v.ownUncalibrated) t += ' (This CT has no committed calibration yet, so its live amps read 0 and the wrong-channel check cannot run until the result is computed.)';
      q('.cgc-text').textContent = t;
      var h = '<tr><th>CT</th><th>mV</th><th>Amps</th><th></th></tr>';
      v.rows.forEach(function (r) {
        h += '<tr' + (r.expected ? ' class="cgc-expected"' : '') + '><td>CT ' + r.ch + (r.expected ? ' (this one)' : '') +
          '</td><td>' + cgcFmt(r.mv, 1) + '</td><td>' + cgcFmt(r.a, 2) + '</td><td>' + (r.flag ? 'CURRENT HERE' : '') + '</td></tr>';
      });
      q('.cgc-rows').innerHTML = h;
      q('.cgc-result').textContent = cgcResultText(v.result, ch);
      q('.cgc-start').disabled = !v.canStart;
      q('.cgc-start').textContent = (v.phase === 'failed' || v.phase === 'cancelled') ? 'Restart guided calibration' : 'Start guided calibration';
      q('.cgc-confirm').disabled = !v.canConfirm;
      q('.cgc-cancel').disabled = !v.canCancel;
      q('.cgc-amps').disabled = !v.canAmps;
    }
    function poll() {
      /* Only a poll that carries the run token is a heartbeat for the firmware dead-man. While the page is hidden
       * the token is withheld (no heartbeat, the firmware turns the relay off) and sent again once visible. */
      var url = '/api/safety/commissioning/ct_guided_cal';
      if (token !== null && visible()) url += '?token=' + encodeURIComponent(String(token));
      return fetchFn(url).then(function (r) { return r.json(); })
        .then(function (j) { last = j; if (cgcView(j, ch).phase === 'idle') token = null; draw(); }).catch(function () {});
    }
    q('.cgc-start').onclick = function () {
      msg = '';
      var b = 'action=start&ch=' + ch + (opts.zone !== undefined && opts.zone !== null ? '&zone=' + opts.zone : '');
      return cgcPost(fetchFn, b).then(function (j) { if (j.ok && typeof j.token === 'number') token = j.token; if (!j.ok) { msg = 'Refused: ' + cgcExplain(j.reason || 'unknown'); } return poll(); });
    };
    q('.cgc-confirm').onclick = function () {
      msg = '';
      return cgcPost(fetchFn, 'action=confirm').then(function (j) { if (!j.ok) { msg = 'Refused: ' + cgcExplain(j.reason || 'unknown'); } return poll(); });
    };
    q('.cgc-cancel').onclick = function () { return cgcPost(fetchFn, 'action=cancel').then(poll); };
    /* No send button: the reading is submitted when the field changes (Enter or leaving the field). */
    q('.cgc-amps').onchange = function () {
      var a = parseFloat(q('.cgc-amps').value);
      if (!(a > 0)) { msg = 'Enter the clamp meter reading in amps.'; draw(); return Promise.resolve(); }
      msg = '';
      return cgcPost(fetchFn, 'action=amps&amps=' + encodeURIComponent(String(a)))
        .then(function (j) { if (!j.ok) { msg = 'Refused: ' + cgcExplain(j.reason || 'unknown'); } else { received = a; } return poll(); });
    };
    draw();
    poll();
    timer = setT(poll, opts.pollMs || 1000);
    /* Closing/hiding the tab must not leave the relay on until the 60 s firmware cap: cancel with keepalive so the
     * request outlives the page. (The backend also drops the relays if the GET poll stops for ~15 s, so a locked phone screen is covered; only pagehide cancels explicitly.) */
    function leaveCancel() {
      if (timer && cgcView(last, ch).active) {
        try { fetchFn('/api/safety/commissioning/ct_guided_cal', { method: 'POST', keepalive: true,
          headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: 'action=cancel' }).catch(function () {}); } catch (e) {}
      }
    }
    if (global.addEventListener) { global.addEventListener('pagehide', leaveCancel);
      /* No visibilitychange cancel: a locked screen only withholds the token (the firmware drops the relay itself). */ }
    return { poll: poll, leaveCancel: leaveCancel, stop: function () {
      if (global.removeEventListener) global.removeEventListener('pagehide', leaveCancel);
      if (timer) { clrT(timer); timer = null; if (cgcView(last, ch).active) { cgcPost(fetchFn, 'action=cancel').catch(function () {}); } } },
      view: function () { return cgcView(last, ch); } };
  }

  /* Light-weight live per-CT amps for the normal calibration sections: reuses the guided-cal GET (its live_a is
   * the Pico's own amps through each committed k_ct), no new endpoint. onAmps(liveAArray|null) every pollMs
   * (default 3 s), paused while the page is hidden. Returns { stop }. */
  function cgcLiveAmps(onAmps, opts) {
    opts = opts || {};
    var fetchFn = opts.fetchFn || global.fetch.bind(global);
    var setT = opts.setTimer || global.setInterval, clrT = opts.clearTimer || global.clearInterval;
    var timer = null;
    function tick() {
      if (global.document && global.document.visibilityState === 'hidden') return Promise.resolve();
      return fetchFn('/api/safety/commissioning/ct_guided_cal').then(function (r) { return r.json(); })
        .then(function (j) { onAmps(j && j.ok !== false && j.live_a ? j.live_a : null); })
        .catch(function () { onAmps(null); });
    }
    tick();
    timer = setT(tick, opts.pollMs || 3000);
    return { tick: tick, stop: function () { if (timer) { clrT(timer); timer = null; } } };
  }
  function cgcLiveText(a) { return (typeof a === 'number' && isFinite(a)) ? 'live ' + a.toFixed(2) + ' A' : 'live n/a'; }

  global.kcCtGuidedCal = { view: cgcView, resultText: cgcResultText, mount: cgcMount, liveAmps: cgcLiveAmps,
                           liveText: cgcLiveText, explain: cgcExplain };

  /* ---- CT setup (wizard step 8, id 7; its Verify CT mapping section follows it on the same screen): one guided run over every heated relay, same route, mode "commission" ----
   * Contract: POST cs_start|cs_heat|cs_skip|cs_amps(+amps)|cs_retry(+step)|cs_next|cs_confirm|cs_cancel; GET returns
   * mode:"commission" while a run exists. The firmware owns every safety rule; this is only the operator UI.
   * ccView() is pure (texts and which buttons show per state); ccMount() reuses cgcPost, token and pagehide plumbing. */
  var CC_ACTIVE = { zero: 1, await_place: 1, sampling_off: 1, energized: 1, sampling_on: 1, await_amps: 1,
                    step_result: 1, review: 1, settling: 1, commit_ready: 1, committing: 1 };
  var CC_AMPS_OK = { sampling_off: 1, energized: 1, sampling_on: 1, await_amps: 1, step_result: 1 };
  var CC_HEAT_STATES = { sampling_off: 1, energized: 1, sampling_on: 1 };
  var CC_WAIT_STATES = { await_place: 1, await_amps: 1, step_result: 1, review: 1 };
  var CC_TOKEN_KEY = 'kcCtSetupToken';
  var STEP_WORDS = { ok: 'measured', skipped: 'skipped', no_ct: 'no current sensor found', ambiguous: 'could not tell which sensor', bad: 'measurement not usable', pending: 'not measured yet' };
  function ccEsc(x) {
    return String(x === undefined || x === null ? '' : x).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }
  function ccNum(v, d) { return (typeof v === 'number' && isFinite(v)) ? v.toFixed(d) : 'n/a'; }
  function ccContactor(label) {
    var m = /\(([^)]*)\)/.exec(String(label || ''));
    return m ? m[1] : String(label || '');
  }
  /* "zone 3 (Bottom)": the number the zones page uses plus the owner's name for it. */
  function ccZoneTxt(n, name) { return 'zone ' + n + (name && name !== ('Zone ' + n) ? ' (' + name + ')' : ''); }
  function ccMapTxt(m) { return (typeof m === 'number' && m >= 0) ? ('CT ' + m) : 'unset'; }
  /* Zone -> CT channel changes between the committed and the new mapping (arrays indexed by 0-based zone). */
  function ccZoneCtChanges(st) {
    var o = (st && st.zone_ct_old) || null, n = (st && st.zone_ct_new) || [], out = [];
    if (!o) return out;
    for (var i = 0; i < n.length; i++) {
      if (o[i] !== n[i]) out.push('zone ' + (i + 1) + ': ' + ccMapTxt(o[i]) + ' -> ' + ccMapTxt(n[i]));
    }
    return out;
  }
  function ccView(st) {
    var v = { phase: 'idle', active: false, foreign: false, text: '', detail: '', canStart: true, canAmps: false, canCancel: false,
      canStop: false, canHeat: false, canSkip: false, canRetry: false, canSave: false, saveKind: '', lastStep: false,
      showTable: false, blocked: false, blockReason: '', warnings: [],
      step: -1, stepCount: 0, cur: null, ch: -1, retryStep: -1, liveRows: false, review: [], steps: [], unheated: [], skipped: [],
      zoneCtChanges: [], waitLeftS: 0, ampsPending: null, keepOpen: false, tech: [] };
    var NL = '\n';
    var ph0 = st && st.mode === 'commission' ? String(st.state || 'idle') : 'idle';
    if (!st || st.ok === false || st.mode !== 'commission') {
      v.text = 'Use this to teach the kiln what its current sensors read, with your clamp meter (a clamp-on ammeter that shows amps). You need one.' + NL +
        'What happens: one heater at a time, the kiln switches that heater on by itself for about 12 seconds and then off. A heater only goes on when you press its Heat button. ' +
        'You put your clamp meter around ONE single wire of that heater (not the whole cable) and read the amps. Nothing is saved until the end, when you check the list and confirm.' + NL +
        'Safety: you work near live wires. Clamp only around a wire you can reach safely. Do not open the electrical box if you are not used to working in it; ask an electrician.';
      if (st && st.ok === false && st.reason) v.tech.push('Kiln message: ' + String(st.reason));
      return v;
    }
    var ph = ph0;
    v.phase = ph;
    v.active = !!CC_ACTIVE[ph];
    v.steps = st.steps || [];
    v.stepCount = typeof st.step_count === 'number' ? st.step_count : v.steps.length;
    v.step = typeof st.step === 'number' ? st.step : -1;
    v.cur = (v.step >= 0 && v.steps[v.step]) ? v.steps[v.step] : null;
    v.warnings = st.warnings || [];
    v.unheated = st.unheated || [];
    v.review = st.review || [];
    v.waitLeftS = (CC_WAIT_STATES[ph] && typeof st.wait_left_s === 'number' && st.wait_left_s > 0) ? Math.ceil(st.wait_left_s) : 0;
    v.ampsPending = (typeof st.amps_pending === 'number' && isFinite(st.amps_pending)) ? st.amps_pending : null;
    v.zoneCtChanges = ccZoneCtChanges(st);
    v.tech.push('Board state: ' + ph + (st.fail_kind ? ' (' + st.fail_kind + ')' : ''));
    if (st.reason) v.tech.push('Board reason: ' + String(st.reason));
    if (v.active && st.own === false) {
      /* Another tab or page owns the run: read-only, no action buttons at all. */
      v.foreign = true;
      v.canStart = false;
      v.text = 'The sensor setup is running in another tab or page. Finish or cancel it there.';
      return v;
    }
    v.canStart = !v.active;
    v.canCancel = v.active && ph !== 'settling' && ph !== 'commit_ready' && ph !== 'committing';
    v.canAmps = !!CC_AMPS_OK[ph];
    v.canStop = !!CC_HEAT_STATES[ph];
    v.keepOpen = v.active;
    v.lastStep = v.stepCount > 0 && v.step + 1 >= v.stepCount;
    var reason = String(st.reason || '');
    var cur = v.cur, ch = cur && typeof cur.ch === 'number' ? cur.ch : -1;
    v.ch = ch;
    var relay = cur ? cur.relay_label : '';
    var stepOf = 'Step ' + (v.step + 1) + ' of ' + v.stepCount;
    var who = cur ? ccZoneTxt(cur.zone, cur.zone_name) : 'this zone';
    var Who = who.charAt(0).toUpperCase() + who.slice(1);
    v.liveRows = ph === 'zero' || ph === 'await_place' || !!CC_HEAT_STATES[ph] || ph === 'await_amps' || ph === 'step_result';
    var bad = cur && (cur.status === 'no_ct' || cur.status === 'ambiguous' || cur.status === 'bad');
    var riseTxt = (cur && ch >= 0 && cur.rise_mv && typeof cur.rise_mv[ch] === 'number') ? ccNum(cur.rise_mv[ch], 0) : 'n/a';
    if (cur) {
      v.tech.push(stepOf + ': zone ' + cur.zone + ', ' + relay + ', status ' + cur.status + ', CT ' + ch + ', rise ' + riseTxt + ' mV, clamp ' +
        ccNum(cur.i_ref_a, 2) + ' A, A_fs ' + ccNum(cur.a_fs_old, 2) + ' -> ' + ccNum(cur.a_fs, 2) + ' A per V RMS' + (cur.note ? ', note: ' + cur.note : ''));
    }
    var lastTxt = v.lastStep
      ? 'This is the last heater: Save and continue then shows what will be saved and asks you to confirm before anything is written.'
      : 'Save and continue then moves on to the next heater.';
    if (ph === 'zero') {
      v.text = 'Now you: wait, and do not put your clamp meter on a wire yet.' + NL +
        'The kiln: all heaters are off. It is measuring the resting value of its current sensors, which takes a few seconds.' + NL +
        'Next: you are asked to put your clamp meter on the first heater\'s wire.';
    } else if (ph === 'await_place') {
      v.text = stepOf + ': ' + who + ', ' + relay + '.' + NL +
        'Now you: open the jaws of your clamp meter and close them around ONE single wire leaving contactor ' + ccContactor(relay) +
        ' (one wire, not the whole cable). Set the meter to amps. Use HOLD/MAX if your meter has it. Then press "Heat ' + who + ' now".' + NL +
        'The kiln: nothing is on yet. After you press the button, this heater is on for about 12 seconds and then switches off by itself.' + NL +
        'Cannot reach this wire, or there is no such heater? Press "Skip this heater".';
      v.canHeat = true; v.canSkip = true;
    } else if (ph === 'sampling_off') {
      v.text = stepOf + ': ' + who + '.' + NL +
        'Now you: keep the clamp meter on the wire. You may type the number already; you will be asked to confirm it when the heater is off.' + NL +
        'The kiln: the heater is still off and the kiln is measuring for a few seconds. Then it switches the heater on by itself for about 12 seconds.';
    } else if (ph === 'energized' || ph === 'sampling_on') {
      v.text = Who + ' is ON: ' + (typeof st.on_left_s === 'number' ? st.on_left_s : '?') + ' s left, then it switches off by itself.' + NL +
        'Now you: read the number (amps) on your clamp meter now. You may type it in the box; you will be asked to confirm it when the heater is off.' + NL +
        'Something wrong? Press "Cancel and switch heater off".';
    } else if ((ph === 'await_amps' || ph === 'step_result') && bad) {
      var tail = ph === 'step_result' ? ' Press Repeat to measure this heater again, or "Skip this heater".' : ' Press Repeat to measure this heater again.';
      if (cur.status === 'no_ct') {
        v.text = 'The heater is off. The kiln\'s own current sensors did not notice any current for ' + who + '.' + NL +
          'Either this heater has no current sensor, or the sensor is not on this heater\'s wire. Do not open the electrical box if you are not used to working in it; ask an electrician.' + NL +
          (ph === 'step_result' ? 'If this heater has no current sensor, press Save and continue to record that. Otherwise press Repeat or "Skip this heater".' : 'Press Repeat to measure this heater again.');
      } else if (cur.status === 'ambiguous') {
        v.text = 'The heater is off. More than one of the kiln\'s current sensors noticed current for ' + who + ', so the kiln cannot tell which one belongs to it.' + NL + tail.trim();
      } else {
        v.text = 'The heater is off. The kiln could not use the measurement for ' + who + '. Check that the number you typed is the amps on your clamp meter, measured around one single wire.' + NL + tail.trim();
      }
      v.canRetry = true; v.canSkip = ph === 'step_result';
      /* no_ct is a finished answer (this relay has no CT): continuing records it as such. */
      if (ph === 'step_result' && cur.status === 'no_ct') { v.canSave = true; v.saveKind = 'next'; }
      v.retryStep = v.step;
    } else if (ph === 'await_amps') {
      v.text = 'The heater is off. The kiln\'s current sensor noticed the current.' + NL +
        'Now you: type in the box the number your clamp meter showed while ' + who + ' was on (in amps), then press Save and continue. ' +
        'If you could not read it, press Repeat to heat this heater again.' + NL + lastTxt;
      v.canSave = true; v.saveKind = 'amps'; v.canRetry = true; v.retryStep = v.step;
    } else if (ph === 'step_result') {
      v.text = 'The heater is off. The kiln worked out the result for ' + who + ' from the ' + ccNum(cur && cur.i_ref_a, 2) + ' A you typed.' + NL +
        'Now you: if that number is wrong, type the right one. Then press Save and continue. Or press Repeat to measure this heater again.' + NL + lastTxt;
      v.canRetry = true; v.retryStep = v.step; v.canSave = true; v.saveKind = 'amps';
    } else if (ph === 'review') {
      v.text = 'The kiln is done measuring. All heaters are off.' + NL +
        'Now you: check the list below. Use Repeat next to a heater to measure it again.' + NL +
        'Next: press Save and continue. You are asked to confirm once more, and only then are the values saved in the safety processor.';
      v.showTable = true;
      v.blocked = !!st.blocked; v.blockReason = String(st.block_reason || '');
      v.canSave = !v.blocked; v.saveKind = 'write';
      v.skipped = v.steps.filter(function (s) { return s.status === 'skipped'; });
      if (v.blocked) v.tech.push('Blocked: ' + v.blockReason);
    } else if (ph === 'settling' || ph === 'commit_ready' || ph === 'committing') {
      v.text = 'Saving. All heaters are off. This takes a few seconds; keep this page open. It cannot be cancelled now.';
    } else if (ph === 'done') {
      v.text = 'The sensor setup is saved. Next: use the section below, "Check which sensor reads which zone".';
    } else if (ph === 'failed') {
      if (st.fail_kind === 'unconfirmed') v.text = 'The kiln could not confirm that the values were saved. Do not assume they were: start the sensor setup again and check the result. All heaters are off.';
      else if (st.fail_kind === 'rejected') v.text = 'The values were not accepted, so they were not saved. All heaters are off. You can start the sensor setup again.';
      else v.text = 'The sensor setup stopped and nothing was saved. All heaters are off. You can start it again.';
      v.canStart = true;
    } else if (ph === 'cancelled') {
      v.text = 'The sensor setup was cancelled and nothing was saved. All heaters are off.';
    } else {
      v.text = 'The sensor setup is in a state this page does not know (see Technical details). Press Cancel. If you are not sure that every heater is off, switch the kiln off at the breaker.';
    }
    /* Why it stopped is shown, not only kept under Technical details: without it the user cannot tell what to put right. */
    if ((ph === 'failed' || ph === 'cancelled') && st.reason && !/^cancelled; nothing was saved$/.test(st.reason)) v.text += NL + 'Reason from the kiln: ' + String(st.reason);
    if (v.waitLeftS > 0) v.text += NL + v.waitLeftS + ' s left to answer; after that this setup cancels itself and nothing is saved.';
    return v;
  }
  function ccReviewConfirmLines(rev, st) {
    var lines = [];
    (rev || []).forEach(function (r) {
      if (!r.write) return;
      var l = 'CT ' + r.ch + ' (' + (r.zones || '') + ', ' + (r.relays || '') + '): full scale ' + ccNum(r.a_fs_old, 2) + ' -> ' +
        ccNum(r.a_fs_new, 2) + ' A, zero ' + ccNum(r.zero_old, 1) + ' -> ' + ccNum(r.zero_new, 1) + ' mV';
      if (typeof r.map_new === 'number' && r.map_old !== r.map_new) l += ', mapping ' + ccMapTxt(r.map_old) + ' -> ' + ccMapTxt(r.map_new);
      lines.push(l);
    });
    ccZoneCtChanges(st).forEach(function (c) { lines.push('Zone CT channel, ' + c); });
    return lines;
  }
  function ccStorage(opts) {
    if (opts.storage) return opts.storage;
    try { return global.sessionStorage || null; } catch (e) { return null; }
  }
  function ccMount(el, opts) {
    opts = opts || {};
    var fetchFn = opts.fetchFn || global.fetch.bind(global);
    var setT = opts.setTimer || global.setInterval, clrT = opts.clearTimer || global.clearInterval;
    var store = ccStorage(opts);
    var last = null, timer = null, msg = '', techMsg = '', token = null, received = null, lastView = null, boxStep = null, boxFill = null, busy = false;
    /* The firmware takes one action at a time: a POST only queues it and the CT task applies it on its next tick
     * (~100 ms, longer while it samples). A second action before that is refused "still being applied". So each
     * chained action waits for the poll to show its effect, a busy refusal is retried for a bounded time, and a
     * reading already sent (the box's change event fires before the button's click) is not sent twice. */
    var sleepFn = opts.sleepFn || function (ms) { return new Promise(function (r) { global.setTimeout(r, ms); }); };
    var applyWaitMs = opts.applyWaitMs || 10000, applyPollMs = opts.applyPollMs || 250;
    var lastSent = null;
    try { var tk = store && store.getItem(CC_TOKEN_KEY); if (tk !== null && tk !== undefined && tk !== '' && isFinite(Number(tk))) token = Number(tk); } catch (e) {}
    function setToken(t) {
      token = t;
      try { if (store) { if (t === null) store.removeItem(CC_TOKEN_KEY); else store.setItem(CC_TOKEN_KEY, String(t)); } } catch (e) {}
    }
    function visible() { return !(global.document && global.document.visibilityState === 'hidden'); }
    el.innerHTML = '<div class="cc-text hint" style="white-space:pre-line;line-height:1.5"></div><div class="cc-keep hint"></div><div class="cc-msg hint"></div><table class="cc-live"></table>' +
      '<label class="cc-amps-wrap">Number on your clamp meter (amps) <input type="number" step="any" min="0.05" class="cc-amps" disabled></label> ' +
      '<button type="button" class="cc-start">Start the sensor setup</button> ' +
      '<button type="button" class="cc-heat" hidden>Heat now</button> ' +
      '<button type="button" class="cc-save" hidden>Save and continue</button> ' +
      '<button type="button" class="cc-retry" hidden>Repeat</button> ' +
      '<button type="button" class="cc-skip" hidden>Skip this heater</button> ' +
      '<button type="button" class="cc-cancel" disabled>Cancel</button>' +
      '<div class="cc-table"></div><div class="cc-steps"></div><div class="cc-notes hint"></div>' +
      '<details class="cc-tech"><summary style="display:list-item;min-height:32px;box-sizing:border-box;padding:0.4em 0;cursor:pointer">Technical details</summary>' +
      '<div class="cc-techbody hint"></div></details>' +
      '<p class="hint">Prefer to type the values by hand (for experts)? Use <a href="/safety/commissioning">Advanced commissioning (/safety/commissioning)</a>.</p>';
    function q(c) { return el.querySelector(c); }
    function startBlock() { return typeof opts.startBlocked === 'function' ? (opts.startBlocked() || '') : ''; }
    function reviewHtml(v) {
      var h = '<table><tr><th>Zone</th><th>Relay</th><th>The sensor\'s scale changes by</th><th>Will be saved</th></tr>';
      v.review.forEach(function (r) {
        var pc = (typeof r.change_pct === 'number') ? ((r.change_pct >= 0 ? '+' : '') + r.change_pct.toFixed(1) + ' %') : (r.write ? 'new (nothing saved before)' : '-');
        h += '<tr><td>' + ccEsc(r.zones) + '</td><td>' + ccEsc(r.relays) + '</td><td>' + ccEsc(pc) + '</td><td>' + (r.write ? 'yes' : 'no') + '</td></tr>';
      });
      h += '</table>';
      if (v.zoneCtChanges.length) h += '<div>Some zones will read a different current sensor than before (listed under Technical details).</div>';
      return h;
    }
    function reviewTechHtml(v) {
      var h = '<table><tr><th>CT</th><th>Zone / relay</th><th>Zone CT mapping</th><th>Full scale A (change)</th><th>Zero mV</th><th>Will write</th></tr>';
      v.review.forEach(function (r) {
        var mp = (typeof r.map_new === 'number') ? (r.map_old === r.map_new ? ccMapTxt(r.map_new) + ' (unchanged)' : ccMapTxt(r.map_old) + ' -> ' + ccMapTxt(r.map_new)) : 'n/a';
        h += '<tr><td>CT ' + ccEsc(r.ch) + '</td><td>' + ccEsc(r.zones) + ' / ' + ccEsc(r.relays) + '</td><td>' + ccEsc(mp) + '</td><td>' +
          ccNum(r.a_fs_old, 2) + ' -> ' + ccNum(r.a_fs_new, 2) + ' (' + (typeof r.change_pct === 'number' ? (r.change_pct >= 0 ? '+' : '') + r.change_pct.toFixed(1) + '%' : 'n/a') +
          ')</td><td>' + ccNum(r.zero_old, 1) + ' -> ' + ccNum(r.zero_new, 1) + '</td><td>' + (r.write ? 'yes' : 'no') + '</td></tr>';
      });
      h += '</table>';
      if (v.zoneCtChanges.length) h += '<div>Zone CT channel changes: ' + ccEsc(v.zoneCtChanges.join('; ')) + '.</div>';
      return h;
    }
    function techHtml(v) {
      var h = techMsg ? '<div>' + ccEsc(techMsg) + '</div>' : '';
      v.tech.forEach(function (t) { h += '<div>' + ccEsc(t) + '</div>'; });
      if (v.unheated.length) h += '<div>Not heated: ' + ccEsc(v.unheated.map(function (u) { return ccZoneTxt(u.zone, u.zone_name) + ': ' + u.why; }).join('; ')) + '.</div>';
      if ((v.phase === 'done' || v.phase === 'review') && v.warnings.length) h += '<div>Kiln notes: ' + ccEsc(v.warnings.join(' ')) + '</div>';
      if (v.liveRows && !v.foreign && last) {
        h += '<table><tr><th>CT</th><th>Zero mV</th><th>Live mV</th><th>Live A</th></tr>';
        for (var c = 0; c < 3; c++) {
          h += '<tr' + (c === v.ch ? ' class="cc-this"' : '') + '><td>CT ' + c + '</td><td>' + ccNum((last.zero_mv || [])[c], 1) + '</td><td>' +
            ccNum((last.live_mv || [])[c], 1) + '</td><td>' + ccNum((last.live_a || [])[c], 2) + '</td></tr>';
        }
        h += '</table>';
      }
      if (v.showTable) h += reviewTechHtml(v);
      return h;
    }
    function syncAmpsBox(v) {
      var box = q('.cc-amps');
      /* A new step, or the start of a fresh heat attempt, never inherits the previous reading. */
      if (boxStep !== v.step || v.phase === 'await_place' || v.phase === 'sampling_off' || !v.active) {
        box.value = ''; boxFill = null;
      }
      boxStep = v.step;
      if (v.phase === 'await_amps' && boxFill !== 'a' + v.step && v.ampsPending !== null && box.value === '') {
        box.value = String(v.ampsPending); boxFill = 'a' + v.step;
      }
      if (v.phase === 'step_result' && boxFill !== 'r' + v.step && v.cur && typeof v.cur.i_ref_a === 'number') {
        box.value = String(v.cur.i_ref_a); boxFill = 'r' + v.step;
      }
    }
    function draw() {
      var v = ccView(last); lastView = v;
      if (typeof opts.onView === 'function') { try { opts.onView(v); } catch (e) {} }
      if (v.phase === 'idle' || v.phase === 'done' || v.phase === 'failed' || v.phase === 'cancelled' || v.phase === 'await_place') { received = null; lastSent = null; }
      syncAmpsBox(v);
      var blockTxt = (v.phase === 'idle' || v.canStart) ? startBlock() : '';
      var t = v.text;
      if (v.phase === 'idle' && blockTxt) t = blockTxt;
      if (v.phase === 'review' && v.blocked) t += '\nSaving is blocked: a heater\'s measurement has to be done again. Use Repeat next to it in the list below. The kiln\'s exact message is under Technical details.';
      if (received !== null && v.canAmps) t += '\nYour number was received: ' + received + ' A.';
      q('.cc-text').textContent = t;
      q('.cc-keep').textContent = (v.keepOpen && !v.foreign) ? 'Keep this page open while the sensor setup runs.' : '';
      q('.cc-msg').textContent = msg;
      q('.cc-live').innerHTML = '';
      var tb = q('.cc-techbody'); if (tb) tb.innerHTML = techHtml(v);
      var start = q('.cc-start');
      start.hidden = v.active || v.phase === 'done' || v.foreign;
      start.disabled = !v.canStart || !!blockTxt;
      start.textContent = (v.phase === 'failed' || v.phase === 'cancelled') ? 'Start the sensor setup again' : 'Start the sensor setup';
      var heat = q('.cc-heat'); heat.hidden = !v.canHeat; heat.textContent = 'Heat ' + (v.cur ? ccZoneTxt(v.cur.zone, v.cur.zone_name) : 'zone') + ' now';
      /* Save and continue stays visible (disabled) on a blocked review, so the operator sees why nothing can be written. */
      var sv = q('.cc-save'); sv.hidden = !(v.canSave || (v.phase === 'review' && !v.foreign)); sv.disabled = !v.canSave || busy;
      q('.cc-retry').hidden = !v.canRetry;
      q('.cc-skip').hidden = !v.canSkip;
      var cn = q('.cc-cancel'); cn.hidden = !!v.foreign; cn.disabled = !v.canCancel;
      cn.textContent = v.canStop ? 'Cancel and switch heater off' : 'Cancel';
      q('.cc-amps').disabled = !v.canAmps;
      var aw = q('.cc-amps-wrap'); if (aw && aw.style) aw.style.display = v.canAmps ? '' : 'none'; /* no box where no number is asked; style, because the page's label rule beats [hidden] */
      q('.cc-table').innerHTML = v.showTable ? reviewHtml(v) : '';
      var sh = '';
      if (v.showTable) {
        v.steps.forEach(function (s, i) {
          sh += '<div>' + ccEsc(ccZoneTxt(s.zone, s.zone_name)) + ', ' + ccEsc(s.relay_label) + ': ' + ccEsc(STEP_WORDS[s.status] || 'not measured yet') +
            ' <button type="button" class="cc-redo" data-redo="' + i + '">Repeat</button></div>';
        });
      }
      q('.cc-steps').innerHTML = sh;
      var nh = '';
      if (v.showTable) {
        if (v.unheated.length) nh += 'Not heated, because no relay is set for them: ' + v.unheated.map(function (u) { return ccZoneTxt(u.zone, u.zone_name); }).join('; ') + '. ';
        if (v.skipped.length) nh += 'Skipped: ' + v.skipped.map(function (s) { return ccZoneTxt(s.zone, s.zone_name) + ', ' + s.relay_label; }).join('; ') + '. ';
      }
      if ((v.phase === 'done' || v.phase === 'review') && (v.warnings || []).length) nh += 'The kiln left a note about this setup; read it under Technical details.';
      q('.cc-notes').textContent = nh;
    }
    function withToken(body) {
      return (token !== null && !/^action=cs_start/.test(body)) ? body + '&token=' + encodeURIComponent(String(token)) : body;
    }
    function act(body) {
      var until = Date.now() + applyWaitMs;
      function once() {
        msg = ''; techMsg = '';
        return cgcPost(fetchFn, withToken(body)).then(function (j) {
          if (j.ok && typeof j.token === 'number') setToken(j.token);
          var why = j.ok ? '' : String(j.error || j.reason || 'unknown');
          if (!j.ok && /still being applied/i.test(why) && Date.now() < until) {
            return sleepFn(applyPollMs).then(poll).then(once);
          }
          if (!j.ok) { msg = 'The kiln did not accept that: ' + why; techMsg = 'Refused: ' + why; }
          return poll();
        }).catch(function () { msg = 'The request did not reach the kiln. Try again.'; techMsg = 'Request failed.'; return poll(); });
      }
      return once();
    }
    /* Poll until pred(view, raw) holds; false (with a message) if the firmware has not got there in time. */
    function waitFor(pred) {
      var until = Date.now() + applyWaitMs;
      function check() {
        if (pred(ccView(last), last)) return Promise.resolve(true);
        if (Date.now() >= until) {
          msg = 'The kiln has not taken that in yet. Press Save and continue again.'; draw();
          return Promise.resolve(false);
        }
        return sleepFn(applyPollMs).then(poll).then(check);
      }
      return check();
    }
    function sameAmps(x, a) { return typeof x === 'number' && Math.abs(x - a) <= 0.005 + a * 1e-4; }
    function poll() {
      /* The token is the firmware dead-man heartbeat. A hidden page withholds it only while the relays are on (the
       * firmware then turns them off by itself); with the relays off it keeps sending it so the run survives. */
      var url = '/api/safety/commissioning/ct_guided_cal';
      var send = token !== null && (visible() || !(last && last.relays_on));
      if (send) url += '?token=' + encodeURIComponent(String(token));
      return fetchFn(url).then(function (r) { return r.json(); })
        .then(function (j) {
          /* Without the token on the GET the firmware reports own:false for our own run; do not read that as foreign. */
          if (!send && token !== null && j && j.own === false) j.own = undefined;
          if (send && j && j.own === false) setToken(null);
          last = j;
          var ph = ccView(j).phase;
          if (ph === 'idle' || ph === 'done' || ph === 'failed' || ph === 'cancelled') setToken(null);
          draw();
        }).catch(function () {});
    }
    function sendAmps() {
      /* WIZ2-R2 L7: Enter comes before the change event that judges a typed comma ("12,345" is 12.345 or 12345): never send it. */
      var ampEl = q('.cc-amps'), mk = ampEl.getAttribute && ampEl.getAttribute('data-kc-comma');
      if (mk && (mk === '2' || /^[+-]?[1-9]\d{0,2}\.\d{3}$/.test(String(ampEl.value)))) {
        msg = 'That number can be read two ways. Write the reading with one decimal point, for example 12.5.'; draw(); return Promise.resolve();
      }
      var a = parseFloat(q('.cc-amps').value);
      if (!(a > 0)) { msg = 'Type the number your clamp meter showed, in amps.'; draw(); return Promise.resolve(); }
      var v = lastView || ccView(last);
      /* provisional (typed while heating) and final readings are different answers; the same one is sent once */
      var key = v.step + ':' + (CC_HEAT_STATES[v.phase] ? 'p' : 'f') + ':' + a;
      if (lastSent === key) return Promise.resolve();
      lastSent = key;
      return act('action=cs_amps&amps=' + encodeURIComponent(String(a))).then(function () {
        if (msg) { lastSent = null; return; }
        received = a; draw();
      });
    }
    q('.cc-start').onclick = function () { return act('action=cs_start'); };
    q('.cc-heat').onclick = function () { return act('action=cs_heat'); };
    q('.cc-skip').onclick = function () { return act('action=cs_skip'); };
    q('.cc-retry').onclick = function () { return act('action=cs_retry&step=' + (lastView ? lastView.retryStep : 0)); };
    q('.cc-cancel').onclick = function () { return act('action=cs_cancel'); };
    q('.cc-amps').onchange = sendAmps;
    q('.cc-amps').onkeydown = function (ev) {
      if (ev && (ev.key === 'Enter' || ev.keyCode === 13)) { if (ev.preventDefault) ev.preventDefault(); return sendAmps(); }
      return undefined;
    };
    q('.cc-steps').onclick = function (ev) {
      var tg = ev && ev.target;
      var i = tg && tg.getAttribute ? tg.getAttribute('data-redo') : null;
      if (i === null || i === undefined || i === '') return Promise.resolve();
      return act('action=cs_retry&step=' + encodeURIComponent(String(i)));
    };
    /* Write the reviewed calibration: re-read the run first, so what the operator is asked about is what is written. */
    function write() {
      var confirmFn = opts.confirmFn;
      var ask = global.kcConfirmConsequentialChange || confirmConsequentialChange;
      return poll().then(function () {
        var cv = ccView(last);
        if (cv.phase !== 'review') { msg = 'The list changed. Look at it again before saving.'; draw(); return null; }
        if (!cv.canSave) { draw(); return null; }
        var lines = ccReviewConfirmLines(last && last.review, last);
        return ask(lines, { confirmFn: confirmFn, skipBusyCheck: true,
          confirmPrefix: 'This saves the current sensor setup in the safety processor\'s permanent memory (its RP2040 flash), so the safety processor will judge the heaters with these values. It WRITES THE SAFETY PROCESSOR\'S (RP2040) FLASH -- CT gain and zero calibration:' })
          .then(function (ok) { if (!ok) { msg = 'Nothing was written.'; draw(); return null; } return act('action=cs_confirm'); });
      });
    }
    /* Accept this step and move on; when the next screen is the review, go straight to the write prompt. */
    function next() {
      var from = ccView(last).step;
      return act('action=cs_next').then(function () {
        if (msg) return false;
        return waitFor(function (nv) { return nv.phase !== 'step_result' || nv.step !== from; });
      }).then(function (moved) {
        return (moved && ccView(last).phase === 'review') ? write() : null;
      });
    }
    /* Save and continue: one button per step. Saves the clamp reading (when new or corrected), accepts the step,
     * and on the last step writes -- there is no separate Write button to miss. A reading that turns out
     * unusable stops here, showing why, with Repeat and Skip. */
    function saveAndContinue() {
      var v = lastView || ccView(last);
      if (!v.canSave || busy) return Promise.resolve();
      busy = true; draw();
      var p;
      if (v.saveKind === 'write') {
        p = write();
      } else if (v.saveKind === 'next') {
        p = next();
      } else {
        var a = parseFloat(q('.cc-amps').value);
        var step = v.step;
        var saved = v.phase === 'step_result' && v.cur && sameAmps(v.cur.i_ref_a, a);
        p = (saved ? Promise.resolve() : sendAmps()).then(function () {
          if (msg || !(a > 0)) return false;
          /* wait until the firmware has computed the result for THIS reading (it may have been sent by the box's
           * change event a moment ago, not by this press) */
          return waitFor(function (nv) { return nv.phase === 'step_result' && nv.step === step && nv.cur && sameAmps(nv.cur.i_ref_a, a); });
        }).then(function (ready) {
          if (!ready) return null;
          var nv = ccView(last);
          if (!nv.cur || nv.cur.status !== 'ok') return null;
          return next();
        });
      }
      return p.then(function () { busy = false; draw(); }, function () { busy = false; draw(); });
    }
    q('.cc-save').onclick = saveAndContinue;
    draw();
    poll();
    timer = setT(poll, opts.pollMs || 1000);
    /* Closing the tab with the heat ON must not leave it on: send a keepalive cancel. With the heat off nothing is
     * cancelled, so Refresh/reload re-mounts and adopts the run via the token in sessionStorage (the firmware
     * dead-man turns the relays off by itself if the page never comes back). Only the page holding the token cancels. */
    function leaveCancel() {
      if (timer && token !== null && lastView && lastView.active && !lastView.foreign && last && last.relays_on) {
        try { fetchFn('/api/safety/commissioning/ct_guided_cal', { method: 'POST', keepalive: true,
          headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: withToken('action=cs_cancel') }).catch(function () {}); } catch (e) {}
      }
    }
    if (global.addEventListener) global.addEventListener('pagehide', leaveCancel);
    function stopTimers() {
      if (global.removeEventListener) global.removeEventListener('pagehide', leaveCancel);
      if (timer) { clrT(timer); timer = null; }
    }
    return { poll: poll, draw: draw, leaveCancel: leaveCancel,
      /* stop() only detaches this widget (a re-render or reload adopts the run again); it never cancels. */
      stop: stopTimers,
      /* True while this page holds a live run that leaving would abandon. */
      isActive: function () { var v = ccView(last); return !!(token !== null && v.active && !v.foreign); },
      /* Operator-confirmed leave: cancel the run this page owns (heat off), then detach. */
      cancelRun: function () {
        var v = ccView(last);
        var p = (token !== null && v.active && !v.foreign) ? cgcPost(fetchFn, withToken('action=cs_cancel')).catch(function () {}) : Promise.resolve();
        return p.then(function () { setToken(null); stopTimers(); });
      },
      view: function () { return ccView(last); } };
  }
  global.kcCtCommission = { view: ccView, mount: ccMount, leaveMessage: 'Leaving this step cancels the sensor setup, switches any heater off and saves nothing. Leave?' };

})(typeof window !== 'undefined' ? window : this);
