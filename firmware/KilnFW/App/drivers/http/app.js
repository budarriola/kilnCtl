// app.js -- shared cross-page behaviours (UI_PLAN.md, Web "page structure
// rework" section 4 items 2/4/5: sticky Stop, connection-lost banner,
// confirm-before-destructive-action). Loaded via `<script defer src="/app.js">`
// from every *_page.html, same ordering caveat as nav.js (see that file's
// header comment) -- only call window.kcConfirm from inside an event-handler
// callback, never from a page's inline <script> top level.
//
// Deliberately does NOT implement UI_PLAN.md section 4 item 3's "one shared
// poller" replacing every page's own setTimeout/fetch chain -- that is a
// materially larger refactor of each page's rendering code (main_page.html's
// poll()/pollExec(), ota_page.html's progress polling, etc.) and is left for
// that follow-on pass. What this file *does* poll (see pollHeartbeat below)
// is its own minimal loop against /api/profile_exec, used only to drive the
// banner and the sticky Stop bar -- an intentional, small duplication of
// whatever request main_page.html already makes to the same endpoint, traded
// for not touching five other pages' rendering logic in this pass. Noted so
// a future consolidation pass knows this is the redundant request to remove.
(function () {
  'use strict';

  // ---- kcEscapeHtml ----------------------------------------------------
  //
  // Shared escape helper for every page that builds markup via innerHTML
  // string concatenation. Any operator- or server-supplied text (zone
  // names, profile names, Wi-Fi SSIDs, fault reason strings, ...) MUST be
  // run through this before being spliced into an HTML string -- a name
  // containing a double quote or "<"/">" can otherwise break out of an
  // attribute or inject an element/event handler that runs in the next
  // person who opens the page's browser. There is no auth on these APIs,
  // so anyone who can reach the board on the network can plant such a
  // payload via a plain POST.
  //
  // Prefer textContent / setAttribute / createElement at the call site
  // when practical -- they can't have this class of bug at all -- but for
  // the many existing places that build a whole innerHTML string in one
  // shot, wrap every dynamic value with this instead of duplicating an
  // escape function per page (this codebase has been bitten by exactly
  // that duplication before).
  window.kcEscapeHtml = function (s) {
    if (s === null || s === undefined) return '';
    return String(s)
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;')
      .replace(/'/g, '&#39;');
  };

  // ---- kcModalStack -------------------------------------------------------
  //
  // Accessibility follow-up (ROADMAP.md "Owner requests 2026-09-22" item 1):
  // the confirm/alert modal, the admin-login modal, and the forgot-password
  // reset modal each register their own `document`-level capture keydown
  // listener, added/removed independently. Multiple listeners on the same
  // target/type/capture triple fire in REGISTRATION order, not stacking
  // (visual) order -- so if a login modal opens on top of an already-open
  // confirm dialog (confirm's listener registered first), a single Escape
  // press used to run the confirm dialog's own unconditional
  // `finish(...)`, closing and cancelling the BOTTOM modal while the login
  // modal -- the one actually on screen and focused -- stayed open. This
  // tiny stack is the shared fix: every modal pushes an id when it opens
  // and pops it when it closes, and each modal's own Escape/Tab handler
  // bails out immediately unless its id is the current top -- so only the
  // topmost modal ever reacts to a key, regardless of listener
  // registration order or which pair of modals is stacked. A login modal
  // "suspended while forgot-password is up" KEEPS its slot (the reset
  // modal simply sits above it) rather than popping and re-pushing: a
  // re-push on resume would jump the login above anything opened on top of
  // the reset modal in the meantime (e.g. a kcAlert landing while the
  // /reset POST is in flight). Every Escape handler that acts also calls
  // stopImmediatePropagation(), so the modal uncovered by that close can
  // never see the same keypress and close as well (two layers per press).
  var kcModalStack = [];
  var kcModalIdSeq = 0;
  function kcModalPush() {
    var id = ++kcModalIdSeq;
    kcModalStack.push(id);
    return id;
  }
  function kcModalPop(id) {
    var i = kcModalStack.lastIndexOf(id);
    if (i !== -1) kcModalStack.splice(i, 1);
  }
  function kcModalIsTop(id) {
    return kcModalStack.length > 0 && kcModalStack[kcModalStack.length - 1] === id;
  }

  // Shared focus-default helper (ROADMAP.md same follow-up item, gap 1):
  // given a modal's required inputs in tab order, focus the first one that
  // is still empty (e.g. username, or the TOTP code field on the reset
  // step), falling back to the last field when every field already has a
  // value (e.g. a browser autofilled both, or the operator re-opens a
  // modal after typing into it and cancelling) -- never blindly the first
  // field regardless of its content.
  function kcFocusFirstEmpty(fields) {
    for (var i = 0; i < fields.length; i++) {
      var el = fields[i];
      if (el && !el.value) { el.focus(); return; }
    }
    var last = fields[fields.length - 1];
    if (last) last.focus();
  }

  // ---- kcSafetyTcIsSeparate ----------------------------------------------
  //
  // ROADMAP.md "Safety TC display audit, 2026-09-05": the single shared
  // predicate every page must call before showing the safety processor's
  // own thermocouple reading/fault as if it were an independent physical
  // sensor. Mirrors safety_tc_is_separate_physical_sensor() (safety_link.h)
  // exactly -- fail-to-shown: hides the reading only when it has been
  // CONFIRMED borrowed (borrowed_known true AND borrowed true). Link down
  // suppresses the display. An older Pico (borrowed_known false) is
  // UNKNOWN, not confirmed borrowed, so it renders as shown, same as a
  // missing tc_is_separate_sensor field on the payload -- fail-to-shown,
  // not fail-to-hidden.
  //
  // Accepts either shape callers already have on hand: zones_http_get.c's
  // safety_wiring object ({link_up, tc_is_separate_sensor}) or a raw
  // safety-link-shaped object ({link_up, borrowed_known, borrowed}) such as
  // dashboard_http.c's /api/status fields once surfaced there.
  window.kcSafetyTcIsSeparate = function (st) {
    if (!st || !st.link_up) return false;
    if (typeof st.tc_is_separate_sensor === 'boolean') return st.tc_is_separate_sensor;
    return !(st.borrowed_known && st.borrowed);
  };

  // ---- thermalGuardWords -----------------------------------------------
  //
  // Single shared decode table for thermal_guard_trip_t (thermal_guard.h),
  // the fault_guard byte that profile_exec_status_t / run_state carry
  // alongside fault_reason. main_page.html and diagnostics_page.html used
  // to each keep their own copy of this table -- exactly the LCD-vs-web
  // drift that safety_trip_words.h was written to stop on the safety side.
  // Keep this table's wording in sync with thermal_guard.h's
  // THERMAL_GUARD_TRIP_* enum comments; add new entries here, not in a page.
  var THERMAL_GUARD_WORDS = {
    0: 'none', 1: 'heating commanded but temperature not rising',
    2: 'temperature moving the wrong direction', 3: 'runaway heating (welded contact / shorted SSR?)',
    4: 'drifted from setpoint after settling', 5: 'over absolute max temperature',
    6: 'under absolute min temperature', 7: 'sensor reading invalid',
    8: 'reading frozen while the element is on', 9: 'cross-zone plausibility check failed',
    10: 'relay autotune: no oscillation seen (element may be dead)'
  };
  window.thermalGuardWords = function (guard) { return THERMAL_GUARD_WORDS[guard] || ('guard ' + guard); };

  // ---- kcConfirm / kcAlert --------------------------------------------
  //
  // A single named seam for "ask before doing something destructive"
  // (UI_PLAN.md item 5: delete a profile, force a relay on, forget a
  // network, factory-reset) and for reporting a failure that used to be a
  // native alert(). kcConfirm used to be a thin wrapper over
  // window.confirm() -- every call site in every page already went
  // through this name instead of calling confirm()/alert() directly, so
  // the owner's "every confirmation popup must be an in-page, cancellable
  // modal that follows the color theme" rule (the login modal above is
  // the reference; ota_page.html's confirmForceProtocol() was the first
  // page-local themed confirm, built before this shared version existed)
  // lands here as a one-file change instead of a grep-and-replace across
  // every page. Both return a Promise now, not a bool, so every existing
  // caller has to become a .then()/await -- same shape kcOtaAuthedFetch
  // callers already use.
  //
  // Reuses the same .kc-login-overlay/.kc-login-panel/.kc-login-actions/
  // .kc-login-cancel tokens the login modal above and confirmForceProtocol()
  // used, plus a wider .kc-confirm-panel rule in theme.css (generalized
  // from ota_page.html's page-local .ota-confirm-panel). `message` may
  // contain literal "\n\n" to split into separate paragraphs; each is
  // rendered via textContent, never innerHTML, so an operator- or server-
  // supplied string spliced into a confirm/alert message can't inject
  // markup. `opts` is optional: {title, okLabel}. Only call from inside an
  // event-handler callback, same rule kcConfirm always had (this file's own
  // header comment).
  var confirmModalEl = null, confirmTitleEl = null, confirmTextEl = null,
      confirmCancelEl = null, confirmOkEl = null;

  function buildConfirmModal() {
    var overlay = document.createElement('div');
    overlay.className = 'kc-login-overlay';
    overlay.setAttribute('hidden', '');
    var panel = document.createElement('div');
    panel.className = 'kc-login-panel kc-confirm-panel';
    panel.setAttribute('role', 'dialog');
    panel.setAttribute('aria-modal', 'true');
    panel.setAttribute('aria-labelledby', 'kc-confirm-title');
    panel.setAttribute('aria-describedby', 'kc-confirm-text');
    panel.innerHTML =
      '<h2 class="kc-login-title" id="kc-confirm-title"></h2>' +
      '<div id="kc-confirm-text"></div>' +
      '<div class="kc-login-actions">' +
      '<button type="button" class="kc-login-cancel">Cancel</button>' +
      '<button type="button" class="kc-confirm-ok"></button>' +
      '</div>';
    overlay.appendChild(panel);
    document.body.appendChild(overlay);
    confirmModalEl = overlay;
    confirmTitleEl = panel.querySelector('#kc-confirm-title');
    confirmTextEl = panel.querySelector('#kc-confirm-text');
    confirmCancelEl = panel.querySelector('.kc-login-cancel');
    confirmOkEl = panel.querySelector('.kc-confirm-ok');
  }

  // Resolves true on OK, false on Cancel/Escape/backdrop -- except in
  // `opts.alertOnly` mode (kcAlert below), which hides the Cancel button
  // and treats Escape/backdrop the same as OK, always resolving true (an
  // alert has nothing to decline). Never rejects. Focus starts on Cancel
  // (the safe choice) when present, else OK; Tab stays inside the panel;
  // focus returns to whatever had it before -- same behaviour as the login
  // modal and confirmForceProtocol() above/below.
  function openConfirmModal(message, opts) {
    if (!confirmModalEl) buildConfirmModal();
    confirmTitleEl.textContent = opts.title || (opts.alertOnly ? 'Notice' : 'Confirm');
    confirmTextEl.textContent = '';
    String(message === null || message === undefined ? '' : message).split('\n\n').forEach(function (para) {
      var p = document.createElement('p');
      p.textContent = para;
      confirmTextEl.appendChild(p);
    });
    confirmOkEl.textContent = opts.okLabel || 'OK';
    confirmCancelEl.style.display = opts.alertOnly ? 'none' : '';
    var previouslyFocused = document.activeElement;
    confirmModalEl.removeAttribute('hidden');
    var kcModalId = kcModalPush();
    (opts.alertOnly ? confirmOkEl : confirmCancelEl).focus();
    return new Promise(function (resolve) {
      function finish(ok) {
        kcModalPop(kcModalId);
        confirmOkEl.removeEventListener('click', onOk);
        confirmCancelEl.removeEventListener('click', onCancel);
        confirmModalEl.removeEventListener('click', onBackdrop);
        document.removeEventListener('keydown', onKeydown, true);
        confirmModalEl.setAttribute('hidden', '');
        if (previouslyFocused && typeof previouslyFocused.focus === 'function') previouslyFocused.focus();
        resolve(ok);
      }
      function onOk(evt) { evt.preventDefault(); finish(true); }
      function onCancel(evt) { evt.preventDefault(); finish(false); }
      function onBackdrop(evt) { if (evt.target === confirmModalEl) finish(!!opts.alertOnly); }
      function onKeydown(evt) {
        // Stacking guard (kcModalStack above): another modal opened on top
        // of this one (e.g. an admin-login modal escalating out of an
        // in-flight confirm) owns the keyboard until it closes.
        if (!kcModalIsTop(kcModalId)) return;
        if (evt.key === 'Escape' || evt.keyCode === 27) {
          evt.preventDefault();
          // One Escape closes one layer: a listener registered after this
          // one must not see the modal uncovered by this close as topmost.
          if (typeof evt.stopImmediatePropagation === 'function') evt.stopImmediatePropagation();
          finish(!!opts.alertOnly);
          return;
        }
        if (evt.key !== 'Tab' && evt.keyCode !== 9) return;
        evt.preventDefault();
        if (opts.alertOnly) { confirmOkEl.focus(); return; }
        (document.activeElement === confirmCancelEl ? confirmOkEl : confirmCancelEl).focus();
      }
      confirmOkEl.addEventListener('click', onOk);
      confirmCancelEl.addEventListener('click', onCancel);
      confirmModalEl.addEventListener('click', onBackdrop);
      document.addEventListener('keydown', onKeydown, true);
    });
  }

  // One modal on screen at a time. There is exactly one overlay/panel, so a
  // second openConfirmModal() while the first is still up would overwrite
  // its text and attach a second set of button listeners -- one click would
  // then answer BOTH callers, the first one with a question it was never
  // shown (e.g. a late kcAlert() from a failed fetch landing on top of an
  // open "Start firing?" confirm). A request that arrives while one is open
  // waits for it to close, then opens in turn; the common, uncontended case
  // still opens synchronously inside the caller's click handler.
  var confirmTail = null;
  function enqueueConfirmModal(message, opts) {
    var run = function () { return openConfirmModal(message, opts); };
    var p = confirmTail ? confirmTail.then(run) : run();
    var tail = p.then(function () {}, function () {});
    confirmTail = tail;
    tail.then(function () { if (confirmTail === tail) confirmTail = null; });
    return p;
  }

  window.kcConfirm = function (message, opts) {
    return enqueueConfirmModal(message, opts || {});
  };

  // Themed replacement for window.alert() -- OK-only, resolves (never
  // rejects) once dismissed by OK, Escape, or a backdrop click.
  window.kcAlert = function (message, opts) {
    var o = { alertOnly: true };
    if (opts && opts.title) o.title = opts.title;
    if (opts && opts.okLabel) o.okLabel = opts.okLabel;
    return enqueueConfirmModal(message, o).then(function () {});
  };

  // Owner report, 2026-09-24: Cancel on the sign-in modal must reject the
  // pending action cleanly with "no error toast, or a quiet 'cancelled'
  // note" -- never the same "could not reach the board" wording a real
  // network/server failure gets, since the board was reached fine and
  // simply refused without a session. window.fetch's own 401/403 handling
  // below throws an Error named 'AuthCancelled' for exactly this case;
  // every page-local .catch() that renders visible error text for a failed
  // /api/ fetch should check this first and skip (or show a quiet note)
  // instead of the "could not reach"/"failed" wording meant for a genuine
  // failure. Exported the same way kcConfirm/kcEscapeHtml are so every page
  // checks the SAME name rather than each re-deriving `err.name ===
  // 'AuthCancelled'` by hand.
  // KCDUR_BEGIN
  // One formatter for every duration or remaining-time estimate the pages show (owner 2026-12-24: "dont show estimates in only minuts if it is longer
  // than an hour"). Under 1 minute "N s", under 10 minutes "M min S s", under 1 hour "N min", from 1 hour "H h MM min" ("H h" on the hour); no value of 60
  // minutes or more is ever shown in minutes only, and rounding to whole minutes happens BEFORE the split so "1 h 60 min" cannot appear. null,
  // NaN, negative or non-numeric gives ''.
  window.kcDur = function (s) {
    if (s === null || s === undefined || s === '' || typeof s === 'boolean') return '';
    s = Number(s);
    if (!isFinite(s) || s < 0) return '';
    s = Math.round(s);
    if (s < 60) return s + ' s';
    if (s < 600) return Math.floor(s / 60) + ' min' + (s % 60 ? ' ' + (s % 60) + ' s' : '');
    var m = Math.round(s / 60);
    if (m < 60) return m + ' min';
    var h = Math.floor(m / 60), mm = m % 60;
    return h + ' h' + (mm ? ' ' + mm + ' min' : '');
  };
  // The same for a count of minutes (peak hold, profile hold, one-sample-per-minute traces): 90 -> "1 h 30 min", 780 -> "13 h".
  window.kcDurMin = function (m) {
    if (m === null || m === undefined || m === '' || typeof m === 'boolean') return '';
    if (Number(m) === 0) return '0 min'; // not "0 s" (a hold-0 firing, an empty trace)
    return window.kcDur(Number(m) * 60);
  };
  // 12-hour clock text for a minute of the day (0 to 1439; 1440 reads as 0): 0 -> "12:00 AM", 960 -> "4:00 PM". One formatter for kcDoneAround and the rates page.
  window.kcClock12 = function (minuteOfDay) {
    var v = ((Math.round(Number(minuteOfDay)) % 1440) + 1440) % 1440, h = Math.floor(v / 60), mi = v % 60;
    return (h % 12 === 0 ? 12 : h % 12) + ':' + (mi < 10 ? '0' : '') + mi + ' ' + (h < 12 ? 'AM' : 'PM');
  };
  // Estimated completion time as a viewer-local 12-hour clock ("7:35 AM"), with the weekday ("Fri 1:10 AM") when it falls on another local day than
  // `nowMs` (default now). The browser's own time zone, never the kiln's setting. '' for an unknown or negative remaining time.
  window.kcDoneAround = function (remainingS, nowMs) {
    if (remainingS === null || remainingS === undefined || remainingS === '' || typeof remainingS === 'boolean') return '';
    var r = Number(remainingS);
    if (!isFinite(r) || r < 0) return '';
    var now = new Date(nowMs === undefined ? Date.now() : nowMs);
    var d = new Date(now.getTime() + Math.round(r) * 1000);
    var clock = window.kcClock12(d.getHours() * 60 + d.getMinutes());
    var sameDay = d.getFullYear() === now.getFullYear() && d.getMonth() === now.getMonth() && d.getDate() === now.getDate();
    var far = d.getTime() - now.getTime() > 5 * 86400000; // from 6 days on a weekday alone is ambiguous: add the date
    var day = ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'][d.getDay()] + (far ? ' ' + d.getDate() + ' ' + ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'][d.getMonth()] : '');
    return (sameDay ? '' : day + ' ') + clock;
  };
  // "13 h 24 min left, done around 7:35 AM" (the caller marks it as an estimate). '' when the remaining time is unknown.
  // mayEndSooner (ATCANDLE-L5): the autotune's warm-up hold may end early, so the time can drop by up to that hold. It is still no upper bound for the whole run: the later phases
  // (settling, the hold at the test temperature) are counted at their expected, not their longest, length. "1 h 5 min left, done around 7:35 AM, maybe sooner (the warm-up hold can end early)".
  // about (G4SAG-R1 M6): the time is counted from the kiln's measured climb to its peak while the firing is put off ("about 13 h 24 min left, done around 7:35 AM").
  window.kcLeftText = function (remainingS, nowMs, mayEndSooner, about) {
    var t = window.kcDur(remainingS);
    if (t === '') return '';
    return (about === true ? 'about ' : '') + t + ' left, done around ' + window.kcDoneAround(remainingS, nowMs) + (mayEndSooner ? ', maybe sooner (the warm-up hold can end early)' : '');
  };
  // ATDWELL-A (owner 2026-12-26: "it keeps adding time"): the sentence for an all-zones autotune that is in its hold (the dwell). at = the /api/autotune document: est_remaining_s = the testing
  // time the engine predicts plus the wait to the next possible acceptance, az_dwell_max_left_s = the latest end of the hold (the 4 h limit, or the 16 h cap if that comes first),
  // az_relay_need_s = the testing time alone. The finish time is one clock when the earliest and the latest differ by 15 min or less, else a range. '' when the hold figures are not there.
  window.kcAtHoldText = function (at, nowMs) {
    if (!at) return '';
    var est = Number(at.est_remaining_s), mx = Number(at.az_dwell_max_left_s), rl = Number(at.az_relay_need_s);
    if (!(mx > 0) || !isFinite(mx) || !(est > 0) || !isFinite(est)) return '';
    if (!(rl > 0) || !isFinite(rl)) rl = est;
    // Both ends are clamped to the 16 hour run cap (57600 s minus the elapsed time): no clock past it is promised.
    var capLeft = Number(at.elapsed_s) > 0 ? Math.max(0, 57600 - Number(at.elapsed_s)) : 57600;
    var fits = mx + rl <= capLeft;
    var late = Math.min(mx + rl, capLeft), early = Math.min(est, capLeft, late); /* the earliest end is never shown after the latest one */
    mx = Math.min(mx, capLeft);
    var text = 'Holding until the heat settles. The hold ends by about ' + window.kcDoneAround(mx, nowMs) + ' at the latest' + (fits ? ', then about ' + window.kcDur(rl) + ' of testing.' : '.');
    text += late - early > 900 ? ' The run finishes between ' + window.kcDoneAround(early, nowMs) + ' and ' + window.kcDoneAround(late, nowMs) + '.' : ' The run finishes around ' + window.kcDoneAround(late, nowMs) + '.';
    if (!fits) text += ' The testing is skipped when it does not fit before the 16 hour limit.';
    return text;
  };
  // ATDWELL-A: the same fields from the PUBLIC GET /api/profile_exec document of the autotune pseudo-profile (id 255), so a logged-out viewer reads the same sentence as the
  // admin (GET /api/autotune is admin only). est_remaining_s = remaining_s (the engine's display estimate), the hold figures are at_hold_max_left_s and at_relay_need_s.
  // null when the document is not a running autotune hold (the two hold figures are 0 outside the hold).
  window.kcAtHoldFields = function (ex) {
    if (!ex || Number(ex.profile_id) !== 255 || ex.state !== 'running') return null;
    var mx = Number(ex.at_hold_max_left_s);
    if (!(mx > 0) || !isFinite(mx)) return null;
    return { est_remaining_s: Number(ex.remaining_s), az_dwell_max_left_s: mx, az_relay_need_s: Number(ex.at_relay_need_s), elapsed_s: Number(ex.elapsed_s) };
  };
  // KCDUR_END
  // KCAZREF_BEGIN
  // atcard: what a FINISHED all-zones autotune did or did not produce, in plain words, shared by the dashboard run card (main_page.html) and the Zones page
  // (zones_page.html) so the two never disagree. Pure: takes the GET /api/autotune status, returns text; the pages show it through textContent.
  // A zone has a result when its az_result kind is full, quick or skipped; kind refused, none or no row at all means no result. The REASON is the one that
  // caused the refusal: the zone's own refused_* flag first, then the run's flags (not_soaked ahead of the relay_* flags), never the relay_skipped that only
  // follows from it.
  var KC_AZ_USABLE = ['full', 'quick', 'skipped'];
  var KC_AZ_TODO_AGAIN = 'Run the autotune again at a lower test temperature.';
  var KC_AZ_TODO_TC = 'Before you run it again, let the kiln cool, switch its breaker off, and check each thermocouple: the tip and tube in place and not touching an element, and every wire tight. A loose or disturbed thermocouple can keep the readings from settling. Then run the autotune again.';
  var KC_AZ_REASONS = {
    not_soaked: { frag: 'did not settle at the test temperature within {limit}, so its heating values could not be worked out', todo: KC_AZ_TODO_TC },
    loop_weak: { frag: 'responded too weakly for the hold measurement alone to give safe heating values, and the relay step did not run to give better ones', todo: 'Run the autotune again.' },
    aborted: { frag: 'was stopped by a safety or fault stop before its result was worked out', todo: 'Check the Safety page for the cause, then run the autotune again.' },
    reach_stop: { frag: 'did not reach the test temperature, so its heating values could not be worked out', todo: 'Check that every element heats (kiln cold and breaker off for any wiring check), then run the autotune again.' },
    test_stop: { frag: 'could not reach or hold the test temperature (it stayed at full power or kept falling), possibly a weak or dead element', todo: 'With the kiln cold and its breaker off, check the elements and their wiring, then run the autotune again.' },
    dwell_none: { frag: 'did not get all zones steady at the test temperature, so the hold could not be measured', todo: KC_AZ_TODO_TC },
    hold_refused: { frag: 'could not be held at the test temperature because the controller refused the hold again and again', todo: 'Run the autotune again; if it repeats, check the Safety page.' },
    pinned_low: { frag: 'had a zone that stayed hotter than the test temperature with its heater off for 30 minutes, because the other zones kept it hot, so it could not be measured', todo: 'Check that zone\'s thermocouple when the kiln is cold and its breaker is off, then run the autotune again.' },
    cp_stop: { frag: 'was stopped at the checkpoint, so no result was worked out', todo: KC_AZ_TODO_AGAIN },
    stopped: { frag: 'was stopped by the operator before its result was worked out', todo: 'Run the autotune again and let it finish.' },
    relay: { frag: 'could not be tuned: the relay step did not run and the hold measurement alone did not give a usable result', todo: KC_AZ_TODO_AGAIN },
    no_l: { frag: 'had no usable dead time measured, so its heating values were not worked out', todo: 'Run the autotune again.' },
    bounds: { frag: 'gave heating values outside the allowed range, so none were stored', todo: 'Run the autotune again.' },
    no_kprime: { frag: 'heated in a way that did not let its response speed be measured, so its heating values could not be worked out', todo: 'Run the autotune again.' },
    unknown: { frag: 'did not produce a result and the board gave no reason', todo: 'Run the autotune again.' }
  };
  var KC_AZ_ZONE_FLAG_KEY = [['refused_aborted', 'aborted'], ['refused_not_soaked', 'not_soaked'], ['refused_loop_weak', 'loop_weak'], ['refused_reach_stop', 'reach_stop'],
    ['refused_test_stop', 'test_stop'], ['refused_dwell_none', 'dwell_none'], ['refused_hold_refused', 'hold_refused'], ['no_kprime', 'no_kprime'], ['no_l', 'no_l'], ['gains_out_of_bounds', 'bounds']];
  var KC_AZ_RUN_FLAG_KEY = [['not_soaked', 'not_soaked'], ['pinned_low', 'pinned_low'], ['test_stop', 'test_stop'], ['reach_stop', 'reach_stop'], ['hold_refused', 'hold_refused'],
    ['dwell_none', 'dwell_none'], ['cp_stop', 'cp_stop'], ['operator_stop', 'stopped'], ['relay_blocked', 'relay'], ['relay_short', 'relay'], ['relay_limit', 'relay'],
    ['relay_window', 'relay'], ['relay_time', 'relay'], ['t_test_budget', 'relay'], ['relay_skipped', 'relay']];
  // The one reason for a zone with no result: zoneFlags (its az_result flag_names) first, then runFlags (the status az_flag_names); abortReason only words the time limit.
  window.kcAzReason = function (zoneFlags, runFlags, abortReason) {
    var zf = Array.isArray(zoneFlags) ? zoneFlags : [], rf = Array.isArray(runFlags) ? runFlags : [], key = 'unknown', i;
    for (i = 0; i < KC_AZ_ZONE_FLAG_KEY.length; i++) { if (zf.indexOf(KC_AZ_ZONE_FLAG_KEY[i][0]) >= 0) { key = KC_AZ_ZONE_FLAG_KEY[i][1]; break; } }
    if (key === 'unknown') { for (i = 0; i < KC_AZ_RUN_FLAG_KEY.length; i++) { if (rf.indexOf(KC_AZ_RUN_FLAG_KEY[i][0]) >= 0) { key = KC_AZ_RUN_FLAG_KEY[i][1]; break; } } }
    var ar = abortReason ? String(abortReason) : '';
    var limit = /16 ?h/.test(ar) ? 'the 16 hour limit' : /4 ?h/.test(ar) ? '4 hours' : 'the time allowed';
    var r = KC_AZ_REASONS[key];
    var todo = r.todo;
    if (key === 'loop_weak') todo = rf.indexOf('relay_time') >= 0 ? 'Run the autotune again at a lower test temperature, so enough time is left for the relay step.' : (rf.indexOf('relay_window') >= 0 || zf.indexOf('relay_window') >= 0) ? 'Run the autotune again. If it repeats, the heater window on the zones page does not suit the relay test of this kiln (a 60 s window with a 10 s shortest on-time is the one that was tested most).' : 'Run the autotune again.';
    if (key === 'reach_stop' && /16 ?h|no longer fits/.test(ar)) todo = 'Run the autotune again at a lower test temperature.';
    return { key: key, frag: r.frag.replace('{limit}', limit), todo: todo };
  };
  // s: the all-zones status (state done). tcZones: the 1-based zones whose thermocouple was disturbed (or none). Returns
  // { noResult: no tuned zone has a result, missing: [{zone (1-based, 0 = the run), key, frag, todo}], text: '' unless something is missing }.
  window.kcAzOutcome = function (s, tcZones) {
    var tz = Array.isArray(s && s.az_tuned_zones) ? s.az_tuned_zones : [];
    var haveBlock = Array.isArray(s && s.az_tuned_zones) && Array.isArray(s && s.az_result); /* a status that lost its result block (it did not fit) is not "no result" */
    var names = Array.isArray(s && s.az_flag_names) ? s.az_flag_names.map(String) : [];
    var res = {};
    (Array.isArray(s && s.az_result) ? s.az_result : []).forEach(function (r) { if (r && r.zone !== null && r.zone !== undefined && !isNaN(r.zone)) res[Number(r.zone)] = r; });
    var missing = [], have = 0;
    tz.forEach(function (z) {
      var r = res[Number(z)];
      if (r && KC_AZ_USABLE.indexOf(r.kind) >= 0) { have++; return; }
      var why = window.kcAzReason(r && r.flag_names, names, s.abort_reason);
      missing.push({ zone: Number(z) + 1, key: why.key, frag: why.frag, todo: why.todo });
    });
    if (!tz.length) { var w0 = window.kcAzReason(null, names, s && s.abort_reason); missing.push({ zone: 0, key: w0.key, frag: w0.frag, todo: w0.todo }); }
    var out = { noResult: have === 0 && haveBlock, missing: missing, text: '' };
    if (!missing.length) return out;
    var keys = {}, todos = [];
    missing.forEach(function (m) { keys[m.key] = true; if (todos.indexOf(m.todo) < 0) todos.push(m.todo); });
    var same = out.noResult && Object.keys(keys).length === 1;
    var cause = same ? 'The kiln ' + missing[0].frag + '.' : missing.map(function (m) { return (m.zone ? 'Zone ' + m.zone : 'The kiln') + ' ' + m.frag + '.'; }).join(' ');
    var reported = '';
    if (s && s.abort_reason && missing.some(function (m) { return m.key === 'test_stop' || m.key === 'reach_stop' || m.key === 'pinned_low' || m.key === 'dwell_none'; }) && !/\d ?(C|F|\u00b0)\b|\u00b0/.test(String(s.abort_reason))) {
      reported = ' The controller reported: "' + String(s.abort_reason) + '".';
    }
    if (out.noResult) {
      var zl = Array.isArray(tcZones) ? tcZones : [];
      var tcs = zl.length === 1 ? ' The thermocouple of zone ' + zl[0] + ' was disturbed: its reading jumped when its heater switched. This is the likely cause.'
        : zl.length > 1 ? ' The thermocouples of zones ' + zl.slice(0, -1).join(', ') + ' and ' + zl[zl.length - 1] + ' were disturbed: their readings jumped when their heaters switched. This is the likely cause.' : '';
      out.text = 'The autotune finished without a result. ' + cause + reported + tcs + ' There is nothing to save, and your heating settings are unchanged. ' + todos.join(' ');
    } else {
      out.text = 'Some zones have no result, so nothing can be saved: Accept needs a result for every tuned zone and saves them together. ' + cause + reported + ' ' + todos.join(' ');
    }
    return out;
  };
  // KCAZREF_END
  // KCRATE_BEGIN
  // The electricity-rate matching rule of docs/ENERGY_RATES.md, in the browser's LOCAL time. schedule is the GET /api/rates shape ({default_price, entries:[{months,
  // days, start_min, end_min, price}]}); date is a Date (default now). The FIRST entry in list order whose month bit, day bit and [start_min, end_min) window all
  // match wins, else default_price. Month bit 0 = January; day bit 0 = Monday (getDay() is 0 = Sunday, hence (getDay() + 6) % 7). Returns {price, index}: price in
  // the schedule's integer unit, index the matching entry or -1 for the default (0 price = "not set"). A number or an invalid Date answers the default price.
  window.kcRatePriceAt = function (schedule, date) {
    var d = date === undefined ? new Date() : date;
    var def = schedule && Number(schedule.default_price) > 0 ? Number(schedule.default_price) : 0;
    if (!(d instanceof Date) || isNaN(d.getTime())) return { price: def, index: -1 };
    return window.kcRatePriceFields(schedule, d.getMonth(), (d.getDay() + 6) % 7, d.getHours() * 60 + d.getMinutes());
  };
  // The same rule on already-split fields: month 0-11, weekday 0 = Monday, minute of day.
  window.kcRatePriceFields = function (schedule, month, wd, minute) {
    var entries = schedule && Array.isArray(schedule.entries) ? schedule.entries : [];
    for (var i = 0; i < entries.length; i++) {
      var e = entries[i];
      if (((e.months >> month) & 1) && ((e.days >> wd) & 1) && minute >= e.start_min && minute < e.end_min) return { price: e.price, index: i };
    }
    return { price: schedule && Number(schedule.default_price) > 0 ? Number(schedule.default_price) : 0, index: -1 };
  };
  // The span [t0ms, t1ms) split wherever the price rule can change: [{fromMs, toMs, price, index}] (index -1 = the default price), adjacent equal pieces merged.
  // Boundaries are each period's start and end on every local day plus local midnights, built with new Date(y, m, d, 0, minute) so daylight saving is right, and
  // the instant of a UTC-offset change itself. A zero-length, reversed or non-numeric span gives [].
  window.kcRateSegments = function (schedule, t0ms, t1ms) {
    var t0 = Number(t0ms), t1 = Number(t1ms);
    if (!isFinite(t0) || !isFinite(t1) || t1 <= t0) return [];
    var entries = schedule && Array.isArray(schedule.entries) ? schedule.entries : [];
    var pts = [t0, t1], d0 = new Date(t0);
    var y = d0.getFullYear(), m = d0.getMonth(), dd = d0.getDate();
    for (var guard = 0; guard < 400; guard++, dd++) {
      var ds = new Date(y, m, dd, 0, 0).getTime();
      if (ds >= t1) break;
      var next = new Date(y, m, dd + 1, 0, 0).getTime();
      pts.push(ds);
      for (var i = 0; i < entries.length; i++) {
        pts.push(new Date(y, m, dd, 0, Number(entries[i].start_min)).getTime());
        pts.push(new Date(y, m, dd, 0, Number(entries[i].end_min)).getTime());
      }
      var off = new Date(ds).getTimezoneOffset();
      if (new Date(next).getTimezoneOffset() !== off) {
        var lo = ds, hi = next;
        while (hi - lo > 1) { var mid = Math.floor((lo + hi) / 2); if (new Date(mid).getTimezoneOffset() === off) lo = mid; else hi = mid; }
        pts.push(hi);
      }
    }
    pts = pts.filter(function (t) { return isFinite(t) && t >= t0 && t <= t1; }).sort(function (a, b) { return a - b; });
    var out = [];
    for (var k = 0; k + 1 < pts.length; k++) {
      if (pts[k + 1] <= pts[k]) continue;
      var r = window.kcRatePriceAt(schedule, new Date(pts[k]));
      var last = out[out.length - 1];
      if (last && last.index === r.index && last.price === r.price) last.toMs = pts[k + 1];
      else out.push({ fromMs: pts[k], toMs: pts[k + 1], price: r.price, index: r.index });
    }
    return out;
  };
  // KCRATE_END
  // KCCOST_BEGIN
  // COST d1 (docs/ENERGY_RATES.md "Dashboard cost card"): pure arithmetic, no DOM.
  var kcTzMemo = { s: null, v: null };
  var kcTzRe = /^(?:<[^>]+>|[A-Za-z]{3,})([+-]?)(\d{1,2})(?::(\d{2}))?(?:(<[^>]+>|[A-Za-z]{3,})(?:([+-]?)(\d{1,2})(?::(\d{2}))?)?(?:,M(\d{1,2})\.([1-5])\.([0-6])(?:\/(\d{1,2})(?::(\d{2}))?(?::\d{2})?)?,M(\d{1,2})\.([1-5])\.([0-6])(?:\/(\d{1,2})(?::(\d{2}))?(?::\d{2})?)?)?)?$/;
  // POSIX TZ (fixed offset, or DST with Mm.w.d[/h] rules) -> spec, parsed once per string. null: unusable, or exactly "UTC0" (the device default = not set).
  function kcTzParse(tz) {
    if (kcTzMemo.s === tz) return kcTzMemo.v;
    var m = typeof tz === 'string' && tz.trim() !== 'UTC0' ? kcTzRe.exec(tz.trim()) : null, v = null;
    if (m && !(m[8] && (m[8] < 1 || m[8] > 12 || m[13] < 1 || m[13] > 12))) {
      var west = (m[1] === '-' ? -1 : 1) * (m[2] * 60 + Number(m[3] || 0)), r = function (k, h) { return { m: m[k] - 1, w: +m[k + 1], d: +m[k + 2], t: (m[k + 3] === undefined ? h : +m[k + 3]) * 60 + Number(m[k + 4] || 0) }; };
      v = { west: west, dst: null };
      if (m[4]) v.dst = { west: m[6] === undefined ? west - 60 : (m[5] === '-' ? -1 : 1) * (m[6] * 60 + Number(m[7] || 0)), a: m[8] ? r(8, 2) : { m: 2, w: 2, d: 0, t: 120 }, b: m[8] ? r(13, 2) : { m: 10, w: 1, d: 0, t: 120 } };
    }
    kcTzMemo.s = tz; kcTzMemo.v = v;
    return v;
  }
  // Wall clock of the device zone at a UTC instant: {month 0-11, wd 0=Mon, minute, off (minutes west)}; null when tz is unusable or not set.
  window.kcTzWall = function (tz, utcMs) {
    var sp = kcTzParse(tz);
    if (!sp) return null;
    var off = sp.west;
    if (sp.dst) {
      var y = new Date(utcMs - sp.west * 60000).getUTCFullYear();
      var at = function (r, w) {
        var first = new Date(Date.UTC(y, r.m, 1)).getUTCDay();
        var dom = 1 + ((r.d - first + 7) % 7) + (r.w - 1) * 7;
        if (dom > new Date(Date.UTC(y, r.m + 1, 0)).getUTCDate()) dom -= 7;
        return Date.UTC(y, r.m, dom) + (r.t + w) * 60000;
      };
      var s0 = at(sp.dst.a, sp.west), s1 = at(sp.dst.b, sp.dst.west);
      if (s0 < s1 ? (utcMs >= s0 && utcMs < s1) : (utcMs >= s0 || utcMs < s1)) off = sp.dst.west;
    }
    var d = new Date(utcMs - off * 60000);
    return { month: d.getUTCMonth(), wd: (d.getUTCDay() + 6) % 7, minute: d.getUTCHours() * 60 + d.getUTCMinutes(), off: off };
  };
  // [t0, t1) split into pieces of one price [{fromMs, toMs, price}]. Device zone: whole-minute steps on its wall clock; else kcRateSegments (browser zone).
  // null when the span needs more than 20000 steps (never a silent undercount).
  window.kcCostSegments = function (schedule, t0, t1, tz) {
    t0 = Number(t0); t1 = Number(t1);
    if (!isFinite(t0) || !isFinite(t1) || t1 <= t0) return [];
    if (!window.kcTzWall(tz, t0)) return window.kcRateSegments(schedule, t0, t1);
    var out = [], t = t0, n = 0;
    while (t < t1) {
      if (n++ >= 20000) return null;
      var next = Math.min(t1, (Math.floor(t / 60000) + 1) * 60000), w = window.kcTzWall(tz, t), price = window.kcRatePriceFields(schedule, w.month, w.wd, w.minute).price;
      var last = out[out.length - 1];
      if (last && last.price === price) last.toMs = next; else out.push({ fromMs: t, toMs: next, price: price });
      t = next;
    }
    return out;
  };
  // Cost (price-integer x kWh) of wh spread evenly over [t0, t1); an empty or reversed span counts as 1 s from t0. null when any piece has price 0 or on overrun.
  function kcCostOf(schedule, wh, t0, t1, tz) {
    if (!(wh > 0)) return 0;
    t1 = Math.max(t1, t0 + 1000);
    var segs = window.kcCostSegments(schedule, t0, t1, tz), c = 0;
    if (!segs || !segs.length) return null;
    for (var i = 0; i < segs.length; i++) {
      if (!(segs[i].price > 0)) return null;
      c += wh / 1000 * ((segs[i].toMs - segs[i].fromMs) / (t1 - t0)) * segs[i].price;
    }
    return c;
  }
  // run: /api/run_energy body; schedule: /api/rates body or null; nowMs: clock at the fetch; remainingS: dashboard remaining-time estimate or null; inRelayStep: the program is in a blocking relay/vent/fan step.
  // Result cost/estTotal are in currency units or null; zoneNote is true when the device zone's offset differs from the browser's.
  window.kcRunCost = function (run, schedule, nowMs, remainingS, tz, inRelayStep) {
    var out = { state: 'none', kwh: 0, cost: null, estTotal: null, source: 'none', belowNameplate: false, endedAgoS: 0, elapsedS: 0, currency: '$', hasRates: false, zoneNote: false, nameplateMissing: false, zeroEnergy: false };
    if (!run || typeof run !== 'object' || (run.state !== 'none' && run.state !== 'running' && run.state !== 'ended')) return null;
    out.state = run.state;
    if (run.state === 'none') return out;
    var unit = schedule && Number(schedule.price_unit) > 0 ? Number(schedule.price_unit) : 0.0001;
    out.hasRates = !!(schedule && typeof schedule === 'object' && Array.isArray(schedule.entries) && schedule.entries.every(function (e) { return e && typeof e === 'object'; }));
    if (out.hasRates && typeof schedule.currency === 'string' && schedule.currency) out.currency = schedule.currency;
    out.source = run.source; out.belowNameplate = !!run.measured_below_nameplate;
    var elapsed = Math.max(0, Number(run.elapsed_s) || 0), ago = Math.max(0, Number(run.ended_ago_s) || 0);
    out.elapsedS = elapsed; out.endedAgoS = ago;
    out.kwh = (Number(run.total_wh) || 0) / 1000;
    var zw = window.kcTzWall(tz, nowMs);
    out.zoneNote = !!zw && zw.off !== new Date(nowMs).getTimezoneOffset();
    out.nameplateMissing = !!run.nameplate_missing; out.zeroEnergy = !(Number(run.total_wh) > 0);
    if (!out.hasRates || out.nameplateMissing || out.zeroEnergy) return out;
    var endMs = nowMs - ago * 1000, startMs = endMs - elapsed * 1000;
    var bs = Number(run.bucket_s) > 0 ? Number(run.bucket_s) : 900;
    var buckets = Array.isArray(run.buckets) ? run.buckets : [], total = 0, c;
    for (var i = 0; i < buckets.length; i++) {
      var b0 = startMs + i * bs * 1000;
      c = kcCostOf(schedule, Number(buckets[i]) || 0, b0, Math.min(b0 + bs * 1000, endMs), tz);
      if (c === null) return out;
      total += c;
    }
    if (Number(run.overflow_wh) > 0) {
      c = kcCostOf(schedule, Number(run.overflow_wh), startMs + buckets.length * bs * 1000, endMs, tz);
      if (c === null) return out;
      total += c;
    }
    out.cost = total * unit;
    if (run.state === 'running' && remainingS !== null && remainingS !== undefined && remainingS !== '' && typeof remainingS !== 'boolean' && Number(remainingS) > 0 && isFinite(Number(remainingS)) && elapsed > 0) {
      var done = Math.floor(elapsed / bs), watts, rem = Number(remainingS);
      // LEFTOVERS-2: in a relay/vent/fan step the heat is mostly off, so the last half hour says nothing about the program still to come: use the whole run's average power there.
      if (done >= 2 && buckets.length >= done && inRelayStep !== true) watts = (Number(buckets[done - 1]) + Number(buckets[done - 2])) * 3600 / (2 * bs);
      else watts = (Number(run.total_wh) || 0) * 3600 / elapsed;
      c = watts > 0 ? kcCostOf(schedule, watts * rem / 3600, nowMs, nowMs + rem * 1000, tz) : null;
      if (c !== null) out.estTotal = (total + c) * unit;
    }
    return out;
  };
  // Card text from kcRunCost's result: {lines, link, note}. kcDur (never minutes-only from an hour).
  window.kcRunCostText = function (r) {
    if (!r) return { lines: ['Cost not available.'], link: false, note: '' };
    if (r.state === 'none') return { lines: ['No firing recorded since the controller started.'], link: false, note: '' };
    var money = function (v) { return r.currency + v.toFixed(2); };
    var kwh = r.kwh.toFixed(1) + ' kWh', lines = [];
    if (r.state === 'running') {
      lines.push('So far: ' + kwh + (r.cost !== null ? ', ' + money(r.cost) : '') + ' (' + window.kcDur(r.elapsedS) + ')');
      if (r.estTotal !== null) lines.push('Estimated total: about ' + money(r.estTotal) + ' (rough)');
    } else {
      lines.push('Last run: ' + kwh + (r.cost !== null ? ', ' + money(r.cost) : '') + ', ended ' + (r.endedAgoS < 60 ? 'just now' : window.kcDur(r.endedAgoS) + ' ago') + ' (ran ' + window.kcDur(r.elapsedS) + ')');
    }
    var src = r.source === 'measured' ? 'From the current sensors.' : r.source === 'estimated' ? 'Estimated from heater on-time and rated power.' : r.source === 'mixed' ? 'Partly from the current sensors, partly estimated.' : '';
    if (src) lines.push(src);
    if (r.zoneNote && r.cost !== null) lines.push("Prices use the kiln's time zone.");
    return { lines: lines, link: !r.nameplateMissing && !r.zeroEnergy && (!r.hasRates || r.cost === null), note: r.nameplateMissing ? 'Element power is not set, so energy cannot be estimated.' : r.belowNameplate && !(r.elapsedS < 900) ? 'The current sensors read well below the rated power of the elements.' : '' };
  };
  // KCCOST_END

  // KCELEM_BEGIN
  // AGEFW-2: the dashboard's "Elements" card. el = the "elements" object of /api/dashboard_public ({state, zone, percent, counted, needed, stage}), names = the
  // user's zone names (index = zone). Returns {lines, warn, again}: the plain sentences of docs/sim/AGEWATCH_STUDY.md "Texts", written for a potter. The
  // percent is shown rounded to 5. Every result ends with the line that says it is a measurement of the heater current. warn is true only for one zone
  // weaker, a step in one zone and wiring changed (the only states that take the warning colour); again says whether "Measure again" makes sense.
  // el.last_use (none, used, fault, short, setup, other) says whether the last finished firing was used; when not, the card says the result comes from an earlier
  // firing and why (after a fault with a normal result only that sentence: no reassuring text).
  // A state this function does not know gives null (no card). The lines are plain text: the caller sets textContent, never innerHTML.
  var EW_START_MIN_PERCENT = 15, EW_START_TOP_FRAC = 0.75; // AGEFW-3: shown loss and program top against the stated maximum (see kcElementsStartNote)
  window.kcElementsText = function (el, names) {
    if (!el || typeof el.state !== 'string') return null;
    var r5 = function (v) { v = Number(v); return v > 0 ? Math.max(5, Math.round(v / 5) * 5) : 0; };
    var pct = r5(el.percent);
    var zi = Math.max(0, Math.round(Number(el.zone) || 0));
    var nm = names && typeof names[zi] === 'string' ? names[zi].trim() : '';
    var zoneThe = nm ? 'The "' + nm + '" zone' : 'Zone ' + (zi + 1);
    // Several zones can be named at once (bit mask "zones"): "The top and middle zones", "Zones 1 and 3". A missing mask means the one zone.
    var mask = Math.round(Number(el.zones) || 0), zl = [];
    for (var b = 0; b < 8; b++) { if (mask & (1 << b)) zl.push(b); }
    if (!zl.length) zl = [zi];
    var plural = zl.length > 1;
    if (!plural) { zi = zl[0]; nm = names && typeof names[zi] === 'string' ? names[zi].trim() : ''; zoneThe = nm ? 'The "' + nm + '" zone' : 'Zone ' + (zi + 1); }
    if (plural) {
      var parts = zl.map(function (i) { var s = names && typeof names[i] === 'string' ? names[i].trim() : ''; return s ? '"' + s + '"' : String(i + 1); });
      var allNamed = zl.every(function (i) { return names && typeof names[i] === 'string' && names[i].trim() !== ''; });
      var joined = parts.length === 2 ? parts[0] + ' and ' + parts[1] : parts.slice(0, -1).join(', ') + ' and ' + parts[parts.length - 1];
      zoneThe = allNamed ? 'The ' + joined + ' zones' : 'Zones ' + joined;
    }
    var heats = plural ? ' heat ' : ' heats ', drew = plural ? ' drew ' : ' drew ', itsEl = plural ? 'Their elements' : 'One of its elements';
    var about = function (what) { return pct > 0 ? 'about ' + pct + ' percent ' + what : what; };
    var lines = [], warn = false, again = true;
    // The last firing was not used for the measurement: one plain sentence why (none when it was used or nothing finished yet).
    var whyOf = { fault: 'The last finished firing ended with a fault, so it was not used for the measurement.', short: 'The last finished firing was too short or not hot enough to be used for the measurement.', setup: 'The current sensor settings were changed during the last finished firing, so it was not used for the measurement.', other: 'The last finished firing could not be used for the measurement.' };
    var why = typeof el.last_use === 'string' && Object.prototype.hasOwnProperty.call(whyOf, el.last_use) ? whyOf[el.last_use] : '';
    switch (el.state) {
      case 'measuring': {
        var n = Math.max(1, Math.round(Number(el.needed) || 3)), c = Math.max(0, Math.min(n, Math.round(Number(el.counted) || 0)));
        // Two rounds of n firings: the first measures (stage 0), the second is compared with it (stage 1). Counted as one row, or the card went from "2 of 3" back to "0 of 3".
        lines.push('Measuring your elements: ' + ((Number(el.stage) > 0 ? n : 0) + c) + ' of ' + (2 * n) + ' firings done. The first result comes after ' + (2 * n) + ' firings.');
        again = false;
        break;
      }
      case 'normal':
        // After a firing that was not used the old result is not repeated as good news (a fault: only the one sentence why).
        if (why && el.last_use === 'fault') return { lines: [why], warn: false, again: again };
        else if (why) lines.push('The elements were last measured in an earlier firing.');
        else lines.push('Elements heat as when they were measured.');
        break;
      case 'weaker':
        lines.push('Your elements draw ' + about('less') + ' current than when they were measured, so they heat ' + about('less') + '. That usually means they are wearing out. A low mains voltage can account for up to 5 percent of it. A changed mains supply or a moved kiln can also do this: if so, press Measure again.');
        break;
      case 'stronger':
        lines.push('Your elements heat ' + about('more') + ' than when they were measured. New elements? Press Measure again to start from here.');
        break;
      case 'zone_weaker':
        lines.push(zoneThe + heats + about('less') + (names && names.length === 2 ? ' than the other zone. ' : ' than the others. ') + itsEl + ' may be worn or broken. Check ' + (plural ? 'them' : 'it') + ' before the next firing.');
        warn = true;
        break;
      case 'step':
        // The percent is the worst zone's (el.zone). With several zones only that one is known to be dead; the others are said to have dropped.
        if (pct >= 100 && plural) {
          var wz = Math.max(0, Math.round(Number(el.zone) || 0)), rest = zl.filter(function (i) { return i !== wz; });
          var one = function (i) { var s = names && typeof names[i] === 'string' ? names[i].trim() : ''; return s ? 'the "' + s + '" zone' : 'zone ' + (i + 1); };
          var w1 = one(wz);
          lines.push(w1.charAt(0).toUpperCase() + w1.slice(1) + ' drew no current in the last firing, and ' + rest.map(one).join(' and ') + ' drew less than before. ' + itsEl + ' may have failed, or a wire or sensor was changed. A changed mains supply or a moved kiln can also do this. If so, or if the first firings were measured too high, press Measure again.');
        } else if (pct >= 100) lines.push(zoneThe + ' drew no current in the last firing. ' + itsEl + ' may have failed, or a wire or sensor was changed. A changed mains supply or a moved kiln can also do this. If so, or if the first firings were measured too high, press Measure again.');
        else lines.push(zoneThe + drew + about('less') + ' current in the last firing than before. ' + itsEl + ' may have failed, or a wire or sensor was changed. A changed mains supply or a moved kiln can also do this. If so, or if the first firings were measured too high, press Measure again.');
        warn = true;
        break;
      case 'wiring':
        lines.push('Two current sensors changed in opposite directions. They may have been swapped. If so, press Measure again.');
        warn = true;
        break;
      case 'no_result':
        lines.push(zoneThe + ': no measurement in the last firing.');
        break;
      default:
        return null;
    }
    if (why) {
      if (el.state !== 'normal' && el.state !== 'measuring') lines.push('The result above comes from an earlier firing.');
      lines.push(why);
    }
    lines.push('This is a measurement of the heater current.');
    return { lines: lines, warn: warn, again: again };
  };
  // AGEFW-3: the notice next to the program choice. DISPLAY ONLY: no start is refused, nothing asks for a confirmation, no decision of the kiln reads it. el = the "elements" object,
  // prog = { topC: the highest target of the chosen program (C), limitC: the highest stated maximum of its heating zones (C, 0 = unknown), zones: bit mask of the zones that heat in
  // it }, topText = the program's top in the user's unit ("1222 °C"), names = the user's zone names. The rule of element_watch_start_note() (persist/element_watch_text.c): every zone
  // weaker, one zone weaker, or a step, by 15 percent or more, in a zone that heats in this program, and a top above 75 percent of the maximum ("may not reach"). A zone that drew no
  // current at all gives no heat, so there the top does not matter ("will probably not reach").
  window.kcElementsStartNote = function (el, prog, topText, names) {
    if (!el || !prog || !(Number(prog.topC) > 0)) return null;
    var heat = Number(prog.zones) & 255, pct = Math.round(Number(el.percent) / 5) * 5, wz = Math.max(0, Math.round(Number(el.zone) || 0));
    var step = el.state === 'step', weak = 0;
    if (el.state === 'weaker') weak = heat;
    else if (step || el.state === 'zone_weaker') weak = (Math.round(Number(el.zones) || 0) || (1 << wz)) & heat;
    if (!weak || !(pct >= EW_START_MIN_PERCENT)) return null;
    var dead = step && pct >= 100 && (weak & (1 << wz)) !== 0;
    if (dead) weak = 1 << wz; // the percent is the worst zone's: only that one is known to be dead
    else if (!(Number(prog.limitC) > 0) || !(Number(prog.topC) > EW_START_TOP_FRAC * Number(prog.limitC))) return null;
    var zl = [], nameOf = function (i) { return names && typeof names[i] === 'string' ? names[i].trim() : ''; };
    for (var b = 0; b < 8; b++) { if (weak & (1 << b)) zl.push(b); }
    var many = zl.length > 1, all = weak === heat && (many || el.state === 'weaker' || !names || names.length < 2);
    var allNamed = zl.every(function (i) { return nameOf(i) !== ''; });
    var parts = zl.map(function (i) { return allNamed ? '"' + nameOf(i) + '"' : String(i + 1); });
    var joined = many ? parts.slice(0, -1).join(', ') + ' and ' + parts[parts.length - 1] : parts[0];
    var who = all ? 'Your elements' : 'The elements of ' + (allNamed ? 'the ' + joined + (many ? ' zones' : ' zone') : (many ? 'zones ' : 'zone ') + joined);
    var top = topText ? topText : 'its top temperature';
    if (dead) return who + ' drew no current when they were last measured. This program will probably not reach ' + top + '.';
    // Several zones dropped: the percent is the worst one's ("up to"), and it is not given when that zone does not heat in this program.
    var much = step && !(weak & (1 << wz)) ? 'clearly' : (step && many ? 'up to ' : 'about ') + pct + ' percent';
    var than = el.state === 'weaker' ? ' weaker than when measured.' : step ? ' weaker than before.' : ' weaker than those of the other zone' + (names && names.length === 2 ? '.' : 's.');
    return who + ' are ' + much + than + ' This program may not reach ' + top + ', or may take longer.';
  };
  // KCELEM_END

  window.kcIsAuthCancelled = function (err) {
    return !!(err && err.name === 'AuthCancelled');
  };

  // A heating run (autotune, current sweep) started from any page other than the dashboard
  // continues on the dashboard, where its status, Abort and result save live. A start warning
  // is kept for the dashboard (shown once); nav is injectable for tests.
  // kind ('autotune' or 'sweep') and its time let the dashboard treat a run started less than 60 s ago as seen; the warning is dropped after 60 s.
  window.kcRunStarted = function (warning, nav, kind) {
    try {
      if (warning) { window.sessionStorage.setItem('kcRunNotice', String(warning)); window.sessionStorage.setItem('kcRunNoticeAt', String(Date.now())); }
      if (kind) { window.sessionStorage.setItem('kcRunKind', String(kind)); window.sessionStorage.setItem('kcRunAt', String(Date.now())); }
    } catch (e) { /* storage off */ }
    (nav || function () { window.location.href = '/'; })();
  };

  // ---- Login-escalation modal + global 401/403 handling -----------------
  //
  // Owner report, 2026-09-21: "When I click something on the site that
  // requires a password it should ask me for one, not just show an
  // authentication required page" -- refined 2026-09-24 to: no page ever
  // shows a login form or redirect on load, ever, including a deep link to
  // an admin-tier page (http_auth_http.c's is_page_shell_get() now serves
  // every page shell directly regardless of session/role); the FIRST time
  // an operator is asked to sign in is when an actual fetch needs it,
  // via ONE shared, cancelable, theme-styled modal covering BOTH refusal
  // shapes -- no session at all (401) and a real session with the wrong
  // role (403 + X-Kiln-Auth-Reason: insufficient_role) -- with the same
  // contract either way: success retries the one action once; Cancel (or
  // Escape, or a backdrop click) rejects it with a distinguishable
  // `AuthCancelled` error (see window.kcIsAuthCancelled below) rather than
  // surfacing a raw 401/403 or navigating the tab away.
  //
  // The 401-vs-403-insufficient-role distinction is exactly what the
  // firmware's two decisions already send: HTTP_AUTH_DECISION_DENY_NO_SESSION
  // is always 401, and HTTP_AUTH_DECISION_DENY_INSUFFICIENT is always 403
  // WITH an X-Kiln-Auth-Reason: insufficient_role header (http_auth_http.c)
  // -- that header exists because a bare 403 is NOT unique to this gate
  // (ota_http.c's verify failure, ota_http_recovery.c's "not in recovery
  // mode", diagnostics_http.c's kiln_auth-namespace refusal,
  // profiles_live_http.c's builtin-origin refusal all also answer 403), so
  // this file checks the header, never the status code alone, before
  // treating a 403 as "wrong role -- offer to elevate".
  var nativeFetch = window.fetch.bind(window);

  // Routes this file must never intercept: the login/bootstrap POSTs
  // themselves (so a wrong password typed INTO the modal, or into
  // login_page.html's own form, reports back to that same form instead of
  // opening a second modal on top of itself) and the passive session
  // routes (ROUTE_TIER_OPEN, never 401/403 -- listed defensively only).
  // /api/auth/logout too (2026-09-24 review): it is USER tier, so logging
  // out on an already-expired session answers 401 -- asking the operator to
  // sign in so they can sign out is exactly backwards.
  function isAuthExemptUrl(url) {
    var path = String(url).replace(/^[a-zA-Z][\w+.-]*:\/\/[^/]+/, '').split('?')[0];
    return path === '/api/auth/login' || path === '/api/auth/bootstrap_password' ||
           path === '/api/auth/session' || path === '/api/auth/session/extend' ||
           path === '/api/auth/logout' ||
           // TOTP password-reset routes (docs/TOTP_PASSWORD_RESET_PLAN.md
           // section 6a): both are ROUTE_TIER_OPEN by design -- a locked-out
           // operator with no session must be able to call them -- so, same
           // reasoning as /api/auth/login above, they must never trigger
           // this wrapper's own login-escalation modal on a 4xx.
           path === '/api/auth/forgot' || path === '/api/auth/reset';
  }

  var loginModalEl = null, loginTitleEl = null, loginUserEl = null, loginPassEl = null,
      loginErrorEl = null, loginFormEl = null, loginCancelEl = null, loginSubmitEl = null,
      loginForgotEl = null;
  // Control handle for the login promise currently on screen (set inside
  // openLoginModal(), cleared by its finish()); null when no login modal is
  // pending. The forgot-password flow uses it to hide/restore that modal
  // without settling or duplicating its promise.
  var loginActiveCtl = null;

  function buildLoginModal() {
    var overlay = document.createElement('div');
    overlay.className = 'kc-login-overlay';
    overlay.setAttribute('hidden', '');
    var panel = document.createElement('form');
    panel.className = 'kc-login-panel';
    // Accessibility (opus review, 2026-09-21): role="dialog" + aria-modal
    // tell a screen reader this is a modal, not decoration; aria-labelledby
    // points at the <h2> so its text is announced as the dialog's name.
    // Focus handling (open/Escape/Tab-trap/restore) is wired up in
    // openLoginModal() below, which is the single place the modal is shown.
    panel.setAttribute('role', 'dialog');
    panel.setAttribute('aria-modal', 'true');
    panel.setAttribute('aria-labelledby', 'kc-login-title');
    panel.innerHTML =
      '<h2 class="kc-login-title" id="kc-login-title">Administrator login required</h2>' +
      '<label for="kc-login-username">Username</label>' +
      '<input id="kc-login-username" type="text" autocomplete="username" required>' +
      '<label for="kc-login-password">Password</label>' +
      '<input id="kc-login-password" type="password" autocomplete="current-password" required>' +
      '<div class="kc-login-error" id="kc-login-error"></div>' +
      '<div class="kc-login-actions">' +
      '<button type="button" class="kc-login-cancel">Cancel</button>' +
      '<button type="submit">Log in</button>' +
      '</div>' +
      '<div class="kc-login-forgot">' +
      '<button type="button" class="kc-login-forgot-link">Forgot password?</button>' +
      '</div>';
    overlay.appendChild(panel);
    document.body.appendChild(overlay);
    loginModalEl = overlay;
    loginFormEl = panel;
    loginTitleEl = panel.querySelector('.kc-login-title');
    loginUserEl = panel.querySelector('#kc-login-username');
    loginPassEl = panel.querySelector('#kc-login-password');
    loginErrorEl = panel.querySelector('#kc-login-error');
    loginCancelEl = panel.querySelector('.kc-login-cancel');
    loginSubmitEl = panel.querySelector('button[type="submit"]');
    loginForgotEl = panel.querySelector('.kc-login-forgot-link');
    loginForgotEl.addEventListener('click', function (evt) {
      evt.preventDefault();
      // Same themed overlay/panel classes as the login modal (owner
      // requirement: the popup follows the color theme) but its own
      // element -- the pending login modal is SUSPENDED (hidden, its
      // keyboard handling paused, its promise still pending) rather than
      // stacked or abandoned. Closing the reset modal -- Cancel or a
      // successful reset -- resumes it, so the operator can then log in
      // (and the original request retries) or Cancel it as usual. Refused
      // while a login POST is in flight (same A2 rule as Cancel/Escape).
      if (!loginActiveCtl || !loginActiveCtl.suspend()) return;
      openForgotPasswordModal();
    });
    return overlay;
  }

  // Shows the modal and resolves `true` (logged in) or `false` (cancelled)
  // -- this never rejects, so a caller's `.then()` never needs its own
  // `.catch()` just to handle a decline; window.fetch's wrapper below is
  // what turns a `false` into the AuthCancelled rejection callers see.
  // `titleText` distinguishes the no-session vs wrong-role wording without
  // needing two separate modals.
  function openLoginModal(titleText) {
    if (!loginModalEl) buildLoginModal();
    loginTitleEl.textContent = titleText;
    loginErrorEl.textContent = '';
    // Password is always cleared -- never leave a typed password sitting in
    // the DOM across opens. Username is NOT force-cleared: a browser that
    // autofills the (autocomplete="username") field, or an operator who
    // typed a username and then cancelled, should not have to retype it,
    // and the focus-default rule right below only makes sense if the field
    // can genuinely already be non-empty.
    loginPassEl.value = '';
    // Focus restoration (opus review, 2026-09-21): whatever had focus
    // before this modal opened -- the button/link that triggered the
    // denied action -- gets it back on close, so keyboard/screen-reader
    // users land where they were rather than at the top of the page.
    var previouslyFocused = document.activeElement;
    loginModalEl.removeAttribute('hidden');
    var kcModalId = kcModalPush();
    // Focus default (ROADMAP.md modal-accessibility follow-up): username
    // if it's empty, else password -- never blindly the username field
    // when it's already filled in.
    kcFocusFirstEmpty([loginUserEl, loginPassEl]);

    return new Promise(function (resolve) {
      var settled = false;
      // A2 (opus review, 2026-09-21): once the login POST is dispatched,
      // Escape/Cancel are ignored until it settles (success, failure, or
      // network error) -- otherwise a slow request racing an impatient
      // Escape press can finish(false) the modal a moment before the POST's
      // own .then() would have finish(true)'d it, so a login that actually
      // SUCCEEDED never retries the original action. There is nothing to
      // cancel once the request is already in flight; the operator can
      // still close the modal after it resolves, same as before.
      var submitting = false;
      // Set while the "Forgot password?" reset modal has this panel hidden
      // in its place: this promise stays pending (so a login after a
      // successful reset still retries the original request), but its
      // document-level keydown handler must not act on keys meant for the
      // other modal (Escape would settle this promise underneath it, and
      // the Tab trap would pull focus into these hidden fields).
      var suspended = false;
      function focusableEls() {
        // Order matches the DOM/tab order inside the panel: username,
        // password, cancel, submit, forgot-password link.
        return [loginUserEl, loginPassEl, loginCancelEl,
                loginFormEl.querySelector('button[type="submit"]'),
                loginForgotEl].filter(Boolean);
      }
      loginActiveCtl = {
        // Refused (false) while the login POST is in flight -- same A2 rule
        // as Escape/Cancel: nothing may hide the modal under a request
        // whose outcome would otherwise be lost.
        suspend: function () {
          // `suspended` too: a second suspend would let a second
          // openForgotPasswordModal() push a second stack id.
          if (submitting || settled || suspended) return false;
          suspended = true;
          loginModalEl.setAttribute('hidden', '');
          // kcModalId stays on the stack: the reset modal pushes above it.
          return true;
        },
        resume: function (noticeText) {
          if (settled) return;
          suspended = false;
          loginPassEl.value = '';
          loginErrorEl.textContent = noticeText || '';
          loginModalEl.removeAttribute('hidden');
          // No re-push: kcModalId kept its slot while suspended (see
          // kcModalStack's header comment).
          kcFocusFirstEmpty([loginUserEl, loginPassEl]);
        }
      };
      function onKeydown(evt) {
        // Stacking guard: bail unless this modal is visually on top --
        // covers both "suspended under forgot-password" (below) and a
        // login modal that escalated on top of an already-open confirm
        // dialog, or vice versa.
        if (!kcModalIsTop(kcModalId)) return;
        if (evt.key === 'Escape' || evt.keyCode === 27) {
          if (submitting) return;
          if (suspended) return; // the reset modal owns Escape right now
          // Same outcome as the Cancel button.
          evt.preventDefault();
          if (typeof evt.stopImmediatePropagation === 'function') evt.stopImmediatePropagation();
          finish(false);
          return;
        }
        if (suspended) return;
        if (evt.key !== 'Tab' && evt.keyCode !== 9) return;
        // Focus trap: Tab/Shift+Tab cycles within the panel instead of
        // escaping to the page behind the overlay.
        var els = focusableEls();
        if (!els.length) return;
        var first = els[0], last = els[els.length - 1];
        if (evt.shiftKey) {
          if (document.activeElement === first || !panelContains(document.activeElement)) {
            evt.preventDefault();
            last.focus();
          }
        } else {
          if (document.activeElement === last || !panelContains(document.activeElement)) {
            evt.preventDefault();
            first.focus();
          }
        }
      }
      function panelContains(el) {
        return !!el && loginFormEl.contains(el);
      }
      function finish(ok) {
        if (settled) return;
        settled = true;
        suspended = false;
        kcModalPop(kcModalId);
        loginActiveCtl = null;
        // The modal's DOM is built ONCE (openLoginModal reuses loginModalEl),
        // so the disabled/"Signing in..." state set by setSubmitting(true)
        // outlives this promise unless it is cleared here. finish(true) --
        // the success path -- returns without any other settle step, so
        // without this the NEXT time the modal opens both buttons are still
        // disabled: Cancel is unclickable and a disabled default submit
        // button also blocks implicit (Enter-key) form submission, leaving
        // the operator unable to log in again without reloading the page.
        setSubmitting(false);
        loginFormEl.removeEventListener('submit', onSubmit);
        loginCancelEl.removeEventListener('click', onCancel);
        loginModalEl.removeEventListener('click', onBackdrop);
        document.removeEventListener('keydown', onKeydown, true);
        loginModalEl.setAttribute('hidden', '');
        if (previouslyFocused && typeof previouslyFocused.focus === 'function') {
          previouslyFocused.focus();
        }
        if (ok && typeof window !== 'undefined' && typeof window.dispatchEvent === 'function' &&
            typeof Event !== 'undefined') {
          // Owner ask, 2026-09-27: a page-local loader that fetched once at
          // load time and swallowed a background 401/403 as AuthCancelled
          // (e.g. the dashboard's #profileSelect picker) has no other way to
          // learn a login later succeeded -- this is the single choke point
          // every successful login passes through (401 retry, 403 role
          // elevation, or a direct openLoginModal() call), so dispatching
          // here covers all of them without any caller special-casing which
          // action triggered the login. Not fired on cancel/decline: nothing
          // changed for a page to re-fetch. Guarded: the node-only test
          // harnesses (test_login_auth_wrapper.js, test_forgot_password_modal.js)
          // run this same code against a minimal fake `window`/`document`
          // with no dispatchEvent/Event, same discipline as this file's other
          // `typeof X !== 'undefined'` feature checks.
          window.dispatchEvent(new Event('kc-login'));
        }
        resolve(ok);
      }
      function onCancel(evt) {
        if (submitting) return;
        evt.preventDefault();
        finish(false);
      }
      // Backdrop cancel (2026-09-24 review): a click that lands on the
      // overlay itself -- outside the panel -- is the same as Cancel. A
      // click inside the panel bubbles up with a different target and is
      // ignored here. Ignored while the login POST is in flight, same A2
      // rule as Escape/Cancel above.
      function onBackdrop(evt) {
        if (evt.target !== loginModalEl) return;
        if (submitting) return;
        evt.preventDefault();
        finish(false);
      }
      function setSubmitting(on) {
        submitting = on;
        if (loginCancelEl) loginCancelEl.disabled = on;
        if (loginSubmitEl) {
          loginSubmitEl.disabled = on;
          loginSubmitEl.textContent = on ? 'Signing in…' : 'Log in';
        }
      }
      function onSubmit(evt) {
        evt.preventDefault();
        if (submitting) return;
        setSubmitting(true);
        loginErrorEl.textContent = '';
        var body = 'username=' + encodeURIComponent(loginUserEl.value) +
                   '&password=' + encodeURIComponent(loginPassEl.value);
        // Login-POST timeout (opus review, 2026-09-21): measured ~0.9s on
        // hardware, but a stalled board would otherwise leave the modal
        // stuck (Escape/Cancel ignored while `submitting`) until the
        // browser's own timeout. 15s covers a 429 lockout ladder's
        // Retry-After without racing it.
        var controller = new AbortController();
        var timedOut = false;
        var timer = setTimeout(function () {
          timedOut = true;
          controller.abort();
        }, 15000);
        // nativeFetch, not window.fetch -- this request must never itself
        // be re-intercepted by the wrapper installed below (it already IS
        // the login attempt).
        nativeFetch('/api/auth/login', {
          method: 'POST',
          headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
          body: body,
          signal: controller.signal
        }).then(function (resp) {
          clearTimeout(timer);
          if (resp.ok) {
            finish(true);
            return;
          }
          setSubmitting(false);
          if (resp.status === 429) {
            // Login lockout ladder: never auto-retry, just surface the
            // server's own Retry-After seconds (same wording as
            // login_page.html's own copy of this).
            var retryAfter = resp.headers.get('Retry-After');
            loginErrorEl.textContent = retryAfter ?
              ('Too many attempts -- try again in ' + retryAfter + 's.') :
              'Too many attempts -- try again later.';
            return;
          }
          return resp.text().then(function (text) {
            loginErrorEl.textContent = window.kcHostRefusalFromText(text) || text || 'Login failed.';
          });
        }).catch(function () {
          clearTimeout(timer);
          setSubmitting(false);
          loginErrorEl.textContent = timedOut ? 'Login timed out.' : 'Network error.';
        });
      }
      loginFormEl.addEventListener('submit', onSubmit);
      loginCancelEl.addEventListener('click', onCancel);
      loginModalEl.addEventListener('click', onBackdrop);
      // Review fix, 2026-09-21: this listener is on `document` (capture
      // phase), not on the panel. A click on the overlay backdrop moves
      // focus to <body>, and a keydown bound to the panel would then never
      // fire -- so both Escape and the Tab trap silently stopped working
      // after one stray click, which is exactly the case a trap exists
      // for. finish() removes it (same capture flag, or removal is a
      // no-op), so no listener outlives the modal.
      document.addEventListener('keydown', onKeydown, true);
    });
  }

  // ---- Forgot-password reset flow (docs/TOTP_PASSWORD_RESET_PLAN.md) -----
  //
  // Same themed overlay/panel idiom as the login modal above (owner
  // requirement: the popup follows the color theme), reached only from the
  // "Forgot password?" link inside it. Two steps in one panel, swapped by
  // toggling `hidden` on two <div> sections rather than two modals:
  //   1. username + 6-digit authenticator code -> POST /api/auth/forgot.
  //      Always 202 with {"reset_token"} per section 6a UNLESS the board's
  //      clock is not SNTP-synced (503) or the shared login-ladder rate
  //      limit is tripped (429, PLAIN TEXT body, not JSON -- never call
  //      resp.json() on that path, only resp.text() if displayed at all).
  //   2. new password (twice, must match) -> POST /api/auth/reset with the
  //      token from step 1. 200 {"ok":true} success; any other status is
  //      the SAME generic failure text as an invalid code, on purpose --
  //      this flow must never reveal whether TOTP is enrolled for the
  //      typed username (enumeration channel).
  // The code is never logged (not even to console on error) and the reset
  // token is held only in a closure variable -- never localStorage/
  // sessionStorage. The token is single-use on this side too: it is nulled
  // the moment the /reset POST is built, and on every close.
  var forgotModalEl = null, forgotPanelEl = null, forgotStep1El = null, forgotStep2El = null,
      forgotUserEl = null, forgotCodeEl = null, forgotErrorEl = null,
      forgotNewPassEl = null, forgotNewPass2El = null, forgotErrorEl2 = null,
      forgotSubmit1El = null, forgotSubmit2El = null;
  var forgotResetToken = null;
  var forgotListenersWired = false;
  // This modal's own kcModalStack id (module-scope, not per-open, since its
  // listener is wired once and reused -- see forgotListenersWired). Pushed
  // in openForgotPasswordModal, popped in closeForgotModal.
  var forgotModalKcId = null;

  function buildForgotModal() {
    var overlay = document.createElement('div');
    overlay.className = 'kc-login-overlay';
    overlay.setAttribute('hidden', '');
    var panel = document.createElement('div');
    panel.className = 'kc-login-panel';
    panel.setAttribute('role', 'dialog');
    panel.setAttribute('aria-modal', 'true');
    panel.setAttribute('aria-labelledby', 'kc-forgot-title');
    panel.innerHTML =
      '<h2 class="kc-login-title" id="kc-forgot-title">Reset password</h2>' +
      '<form class="kc-forgot-step" id="kc-forgot-step1">' +
      '<label for="kc-forgot-username">Username</label>' +
      '<input id="kc-forgot-username" type="text" autocomplete="username" required>' +
      '<label for="kc-forgot-code">6-digit authenticator code</label>' +
      '<input id="kc-forgot-code" type="text" inputmode="numeric" pattern="[0-9]{6}" ' +
      'maxlength="6" autocomplete="one-time-code" required>' +
      '<div class="kc-login-error" id="kc-forgot-error"></div>' +
      '<div class="kc-login-actions">' +
      '<button type="button" class="kc-login-cancel" id="kc-forgot-cancel1">Cancel</button>' +
      '<button type="submit" id="kc-forgot-submit1">Continue</button>' +
      '</div>' +
      '</form>' +
      '<form class="kc-forgot-step" id="kc-forgot-step2" hidden>' +
      '<label for="kc-forgot-newpass">New password</label>' +
      '<input id="kc-forgot-newpass" type="password" autocomplete="new-password" required>' +
      '<label for="kc-forgot-newpass2">New password (again)</label>' +
      '<input id="kc-forgot-newpass2" type="password" autocomplete="new-password" required>' +
      '<div class="kc-login-error" id="kc-forgot-error2"></div>' +
      '<div class="kc-login-actions">' +
      '<button type="button" class="kc-login-cancel" id="kc-forgot-cancel2">Cancel</button>' +
      '<button type="submit" id="kc-forgot-submit2">Reset password</button>' +
      '</div>' +
      '</form>';
    overlay.appendChild(panel);
    document.body.appendChild(overlay);
    forgotModalEl = overlay;
    forgotPanelEl = panel;
    forgotStep1El = panel.querySelector('#kc-forgot-step1');
    forgotStep2El = panel.querySelector('#kc-forgot-step2');
    forgotUserEl = panel.querySelector('#kc-forgot-username');
    forgotCodeEl = panel.querySelector('#kc-forgot-code');
    forgotErrorEl = panel.querySelector('#kc-forgot-error');
    forgotNewPassEl = panel.querySelector('#kc-forgot-newpass');
    forgotNewPass2El = panel.querySelector('#kc-forgot-newpass2');
    forgotErrorEl2 = panel.querySelector('#kc-forgot-error2');
    forgotSubmit1El = panel.querySelector('#kc-forgot-submit1');
    forgotSubmit2El = panel.querySelector('#kc-forgot-submit2');
    return overlay;
  }

  // Generic, enumeration-safe failure text -- used for every non-success
  // status on both routes except the two the plan calls out by name (503
  // clock-not-synced, 429 rate limit), which get their own, more useful
  // wording since neither one reveals anything about a specific account.
  var KC_FORGOT_GENERIC_FAIL = 'Could not reset the password. Check the code and try again.';

  function kcForgotStatusMessage(status, bodyText) {
    if (status === 503) return 'Board clock is not synced yet -- codes will not validate. Try again shortly.';
    if (status === 429) {
      // Plain-text ladder body (section 6a review correction) -- never
      // parsed as JSON. Shown verbatim if present (it already carries a
      // human-readable "try again in Ns" message), else a generic fallback.
      return (bodyText && String(bodyText).trim()) || 'Too many attempts -- try again later.';
    }
    return KC_FORGOT_GENERIC_FAIL;
  }

  // Bumped on every open and close: a /forgot or /reset response that
  // lands after the operator cancelled (or reopened) the modal belongs to a
  // dead attempt and must not advance the step, store a token, or reopen
  // the login panel.
  var forgotGeneration = 0;

  function forgotModalVisible() {
    return !!forgotModalEl && !forgotModalEl.hasAttribute('hidden');
  }

  // Clears every typed value and the token. `noticeText`, if given, is
  // shown on the login panel this returns to (see loginActiveCtl above).
  function closeForgotModal(noticeText) {
    if (!forgotModalEl) return;
    forgotGeneration++;
    forgotModalEl.setAttribute('hidden', '');
    forgotResetToken = null; // never persisted anywhere else -- discard now
    if (forgotUserEl) forgotUserEl.value = '';
    if (forgotCodeEl) forgotCodeEl.value = '';
    if (forgotNewPassEl) forgotNewPassEl.value = '';
    if (forgotNewPass2El) forgotNewPass2El.value = '';
    if (forgotErrorEl) forgotErrorEl.textContent = '';
    if (forgotErrorEl2) forgotErrorEl2.textContent = '';
    if (forgotSubmit1El) forgotSubmit1El.disabled = false;
    if (forgotSubmit2El) forgotSubmit2El.disabled = false;
    forgotStep1El.hidden = false;
    forgotStep2El.hidden = true;
    if (forgotModalKcId !== null) { kcModalPop(forgotModalKcId); forgotModalKcId = null; }
    if (loginActiveCtl) loginActiveCtl.resume(noticeText);
  }

  // Back to step 1 with a message -- used when a /reset attempt fails,
  // since the token it carried was already spent (single-use).
  function forgotBackToStep1(message) {
    forgotResetToken = null;
    forgotNewPassEl.value = '';
    forgotNewPass2El.value = '';
    forgotErrorEl2.textContent = '';
    forgotCodeEl.value = '';
    forgotStep2El.hidden = true;
    forgotStep1El.hidden = false;
    forgotErrorEl.textContent = message;
    forgotCodeEl.focus();
  }

  function openForgotPasswordModal() {
    if (!forgotModalEl) buildForgotModal();
    forgotGeneration++;
    forgotStep1El.hidden = false;
    forgotStep2El.hidden = true;
    forgotErrorEl.textContent = '';
    forgotErrorEl2.textContent = '';
    // Carry over whatever username the operator already typed into the
    // login modal this reset was opened from -- they've already told us
    // who they are once, and it lets the focus-default rule below send
    // focus straight to the TOTP code field instead of making them retype
    // a username they just entered a moment ago.
    forgotUserEl.value = (typeof loginUserEl !== 'undefined' && loginUserEl && loginUserEl.value) || '';
    forgotCodeEl.value = '';
    forgotNewPassEl.value = '';
    forgotNewPass2El.value = '';
    forgotSubmit1El.disabled = false;
    forgotSubmit2El.disabled = false;
    forgotResetToken = null;
    forgotModalEl.removeAttribute('hidden');
    // Never leak an id if this is somehow re-opened while still open.
    if (forgotModalKcId !== null) kcModalPop(forgotModalKcId);
    forgotModalKcId = kcModalPush();
    // Focus default (ROADMAP.md modal-accessibility follow-up): username if
    // empty, else the 6-digit TOTP code field on this reset step.
    kcFocusFirstEmpty([forgotUserEl, forgotCodeEl]);
    if (forgotListenersWired) return;
    forgotListenersWired = true;

    function onCancel(evt) {
      evt.preventDefault();
      closeForgotModal();
    }
    function onBackdrop(evt) {
      if (evt.target !== forgotModalEl) return;
      closeForgotModal();
    }
    function visibleFocusables() {
      var step = forgotStep1El.hidden ? forgotStep2El : forgotStep1El;
      return Array.prototype.slice.call(step.querySelectorAll('input, button'))
        .filter(function (el) { return !el.disabled; });
    }
    // Registered once for the page's lifetime, so it must stay inert while
    // the modal is hidden -- otherwise every Escape anywhere on the page
    // would be swallowed (preventDefault) after the first open.
    function onKeydown(evt) {
      if (!forgotModalVisible()) return;
      if (!kcModalIsTop(forgotModalKcId)) return;
      if (evt.key === 'Escape' || evt.keyCode === 27) {
        evt.preventDefault();
        // This listener is registered once, during the first login modal;
        // every later login modal's own capture listener on `document` runs
        // AFTER it. closeForgotModal() resumes that login synchronously, so
        // without this the same Escape would fall through and cancel it.
        if (typeof evt.stopImmediatePropagation === 'function') evt.stopImmediatePropagation();
        closeForgotModal();
        return;
      }
      if (evt.key !== 'Tab' && evt.keyCode !== 9) return;
      // Focus trap, same shape as the login modal's.
      var els = visibleFocusables();
      if (!els.length) return;
      var first = els[0], last = els[els.length - 1];
      var inside = !!document.activeElement && forgotPanelEl.contains(document.activeElement);
      if (evt.shiftKey) {
        if (document.activeElement === first || !inside) { evt.preventDefault(); last.focus(); }
      } else {
        if (document.activeElement === last || !inside) { evt.preventDefault(); first.focus(); }
      }
    }
    forgotModalEl.querySelector('#kc-forgot-cancel1').addEventListener('click', onCancel);
    forgotModalEl.querySelector('#kc-forgot-cancel2').addEventListener('click', onCancel);
    forgotModalEl.addEventListener('click', onBackdrop);
    document.addEventListener('keydown', onKeydown, true);

    function onStep1Submit(evt) {
      evt.preventDefault();
      if (forgotSubmit1El.disabled) return;
      var gen = forgotGeneration;
      forgotErrorEl.textContent = '';
      forgotSubmit1El.disabled = true;
      var body = 'username=' + encodeURIComponent(forgotUserEl.value) +
                 '&code=' + encodeURIComponent(forgotCodeEl.value);
      nativeFetch('/api/auth/forgot', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: body
      }).then(function (resp) {
        if (gen !== forgotGeneration) return;
        if (resp.status === 202) {
          return resp.json().then(function (data) {
            if (gen !== forgotGeneration) return;
            forgotResetToken = (data && typeof data.reset_token === 'string' && data.reset_token) || null;
            if (!forgotResetToken) {
              forgotErrorEl.textContent = KC_FORGOT_GENERIC_FAIL;
              return;
            }
            // The code has done its job -- do not leave it in the DOM.
            forgotCodeEl.value = '';
            forgotStep1El.hidden = true;
            forgotStep2El.hidden = false;
            forgotNewPassEl.value = '';
            forgotNewPass2El.value = '';
            forgotNewPassEl.focus();
          });
        }
        if (resp.status === 429) {
          return resp.text().then(function (text) {
            if (gen !== forgotGeneration) return;
            forgotErrorEl.textContent = kcForgotStatusMessage(429, text);
          });
        }
        if (resp.status === 403) {
          return resp.text().then(function (text) {
            if (gen !== forgotGeneration) return;
            forgotErrorEl.textContent = window.kcHostRefusalFromText(text) || kcForgotStatusMessage(403, null);
          });
        }
        forgotErrorEl.textContent = kcForgotStatusMessage(resp.status, null);
      }).catch(function () {
        if (gen !== forgotGeneration) return;
        forgotErrorEl.textContent = 'Network error.';
      }).then(function () {
        if (gen !== forgotGeneration) return;
        forgotSubmit1El.disabled = false;
      });
    }

    function onStep2Submit(evt) {
      evt.preventDefault();
      if (forgotSubmit2El.disabled) return;
      forgotErrorEl2.textContent = '';
      if (forgotNewPassEl.value !== forgotNewPass2El.value) {
        forgotErrorEl2.textContent = 'Passwords do not match.';
        return;
      }
      // Weak password: refuse here, token still unspent, so the operator just retypes.
      var pwProblem = window.kcResetPasswordProblem(forgotNewPassEl.value, forgotUserEl.value);
      if (pwProblem) {
        forgotErrorEl2.textContent = pwProblem;
        return;
      }
      if (!forgotResetToken) {
        // Token was discarded or already spent -- restart at step 1 rather
        // than POSTing a reset with nothing to authorize it.
        forgotBackToStep1(KC_FORGOT_GENERIC_FAIL);
        return;
      }
      var gen = forgotGeneration;
      // Single use: the token leaves this closure exactly once, in this
      // request's body. Any retry has to go back through step 1.
      var token = forgotResetToken;
      var retryToken = token; // restored only when the board refuses a weak password (it does not spend the token then)
      forgotResetToken = null;
      forgotSubmit2El.disabled = true;
      var body = 'username=' + encodeURIComponent(forgotUserEl.value) +
                 '&reset_token=' + encodeURIComponent(token) +
                 '&new_password=' + encodeURIComponent(forgotNewPassEl.value);
      token = null;
      nativeFetch('/api/auth/reset', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: body
      }).then(function (resp) {
        if (gen !== forgotGeneration) return;
        if (resp.status === 200) {
          return resp.json().then(function (data) {
            if (gen !== forgotGeneration) return;
            if (data && data.ok === true) {
              // Back to the (still pending) login modal so the operator
              // signs in with the password just set; that login then
              // retries whatever request originally raised the modal.
              closeForgotModal('Password reset. Log in with the new password.');
              return;
            }
            forgotBackToStep1(KC_FORGOT_GENERIC_FAIL);
          });
        }
        if (resp.status === 400) {
          // F2: the firmware checks strength (including the AP SSID / AP password rule the
          // client cannot see) BEFORE spending the token and says so with reason=weak_password.
          return resp.text().then(function (text) {
            if (gen !== forgotGeneration) return;
            var weak = false;
            try { weak = JSON.parse(text).reason === 'weak_password'; } catch (e) { weak = false; }
            if (weak && retryToken) {
              forgotResetToken = retryToken;
              forgotErrorEl2.textContent = 'The board refused that password (too weak, or it matches the Wi-Fi name or password). ' +
                'Choose a different one; wait a few seconds if it says to try again later.';
              return;
            }
            forgotBackToStep1(kcForgotStatusMessage(400, null));
          });
        }
        if (resp.status === 429) {
          return resp.text().then(function (text) {
            if (gen !== forgotGeneration) return;
            // LOW-6: the 429 is refused before the token is looked up, so the token is still
            // unspent -- keep it and stay on step 2 so the user can retry after the backoff.
            if (retryToken) {
              forgotResetToken = retryToken;
              forgotErrorEl2.textContent = kcForgotStatusMessage(429, text);
              return;
            }
            forgotBackToStep1(kcForgotStatusMessage(429, text));
          });
        }
        if (resp.status === 403) {
          return resp.text().then(function (text) {
            if (gen !== forgotGeneration) return;
            forgotBackToStep1(window.kcHostRefusalFromText(text) || kcForgotStatusMessage(403, null));
          });
        }
        forgotBackToStep1(kcForgotStatusMessage(resp.status, null));
      }).catch(function () {
        if (gen !== forgotGeneration) return;
        forgotBackToStep1('Network error.');
      }).then(function () {
        retryToken = null;
        if (gen !== forgotGeneration) return;
        forgotSubmit2El.disabled = false;
      });
    }

    forgotStep1El.addEventListener('submit', onStep1Submit);
    forgotStep2El.addEventListener('submit', onStep2Submit);
  }

  // ---- Which refusals may raise the modal (2026-09-24 review) ----------
  //
  // The owner's rule is "don't show the login until I do something that
  // would require it". The dashboard ("/") loads and polls a few gated
  // routes in the background (/api/zones, /api/autotune every 10 s, the
  // profile list), so "any 401 opens the modal" meant the modal popped on
  // page load and again every 10 s after each Cancel. A refusal may open
  // the modal only when:
  //   - the request was made while a user gesture (click/submit/change/
  //     keydown) was being dispatched, or it is a write (non-GET/HEAD)
  //     issued shortly after one (a click handler that first reads, then
  //     POSTs); or
  //   - the tab is on a gated page the operator deliberately navigated to
  //     (anything but the dashboard) and has not already declined the
  //     modal on this page load; or
  //   - a modal is already open (the request just joins that login); or
  //   - the caller passed `__kcUserAction: true` in init: a read the
  //     operator's own action issues outside the gesture's synchronous
  //     dispatch (a PID popup opened from a timer would fire from a
  //     setTimeout, so no click/keydown is on the stack when it fetches).
  // Every other refusal rejects quietly with AuthCancelled (prompted:
  // false), so the page's own kcIsAuthCancelled() check keeps it silent.
  var kcGestureActive = false, kcLastGestureAt = 0;
  var KC_WRITE_AFTER_GESTURE_MS = 3000;
  function kcNoteGesture(evt) {
    // Typing/clicking inside the modal itself is not a new page action.
    if (loginModalEl && evt && evt.target && loginModalEl.contains(evt.target)) return;
    if (forgotModalEl && evt && evt.target && forgotModalEl.contains(evt.target)) return;
    kcGestureActive = true;
    kcLastGestureAt = Date.now();
    setTimeout(function () { kcGestureActive = false; }, 0);
  }
  ['click', 'submit', 'change', 'keydown'].forEach(function (type) {
    document.addEventListener(type, kcNoteGesture, true);
  });
  // Answering a confirmation is a user gesture too (2026-09-24 second
  // review): the dashboard's Run button asks "Start firing ... now?", then
  // POSTs /api/profile_exec/start, and an operator who took over 3 s on
  // that question must not have the POST refused quietly. This used to
  // need a window.confirm() hook, since a native dialog dispatches no DOM
  // event. kcConfirm()'s themed modal is answered by a real click (or an
  // Enter/Space keydown on its focused button), which kcNoteGesture() above
  // already records -- the modal is not loginModalEl/forgotModalEl -- so no
  // hook is needed, and none may be added: no native dialog is ever raised
  // (tools/check_no_native_dialogs_in_ui.ps1).
  function kcRequestIsUserInitiated(method) {
    if (kcGestureActive) return true;
    var m = String(method || 'GET').toUpperCase();
    return m !== 'GET' && m !== 'HEAD' && (Date.now() - kcLastGestureAt) < KC_WRITE_AFTER_GESTURE_MS;
  }
  function kcPageIsDashboard() {
    return window.location.pathname === '/';
  }

  // Only one modal in flight at a time -- if a second 403 arrives while the
  // operator is still typing into the first prompt, it waits on the SAME
  // login instead of stacking a second overlay on top.
  var pendingLogin = null;
  // Set once the operator declines the modal on this page load (Cancel,
  // Escape, backdrop): from then on only an explicit action can raise it
  // again, so a background poll never re-nags. See kcRequestIsUserInitiated.
  var authPromptDeclined = false;
  // Mirrors GET /api/auth/session's bootstrap_needed (web auth on, no
  // administrator credential configured yet) -- refreshed by every
  // pollSession() tick, same lifetime/reliability as lastKnownRole. Starts
  // false (fail-safe: an unknown state never redirects away from whatever
  // the operator is doing).
  //
  // Bug fixed here (2026-09-28, post d25d5ccf): buildLoginModal()'s popup
  // has only username/password fields, the same POST /api/auth/login the
  // board refuses outright with no credential configured -- it can never
  // succeed while bootstrap_needed is true. Before the page-gate/dashboard-
  // only change, an unauthenticated full navigation to a gated page was
  // redirected server-side to /login?return=..., and THAT page (login_page.html)
  // already knows how to show the bootstrap form instead of the login form.
  // Losing that redirect (replaced by this popup) silently closed off
  // first-run/lockout-recovery bootstrap on every page but '/' and '/login'
  // themselves. ensureAdminLogin() is the single choke point every login
  // prompt (page gate + the fetch wrapper's 401/403 retry) goes through, so
  // fixing it here covers both without touching route_tier_table.h (no
  // route gets looser) or the popup's own DOM.
  var lastKnownBootstrapNeeded = false;
  function authPromptAllowed(userInitiated) {
    if (pendingLogin) return true;
    if (userInitiated) return true;
    return !authPromptDeclined && !kcPageIsDashboard();
  }
  // Sends the operator to the one page that can actually complete
  // first-run/lockout-recovery bootstrap, carrying the page they were on so
  // login_page.html's own loginReturnPath() can send them back after either
  // form succeeds. location.pathname always starts with "/", but can itself
  // start with "//" (http://board//x) -- loginReturnPath() is the one
  // open-redirect guard and rejects that shape back to "/", so nothing is
  // re-validated here. One-shot: a second caller never re-navigates.
  var kcBootstrapRedirected = false;
  function kcRedirectToBootstrap() {
    if (kcBootstrapRedirected) return;
    kcBootstrapRedirected = true;
    var ret = (window.location.pathname || '/') + (window.location.search || '');
    window.location.href = '/login?return=' + encodeURIComponent(ret);
  }
  // First-load race (review fix, 2026-09-28): lastKnownBootstrapNeeded
  // starts false until the first pollSession() answer lands, and a page's
  // own first data fetch usually 401s before that -- so the login-only
  // popup is already open (pendingLogin set) by the time the poll learns
  // bootstrap is needed, and maybeGateThisPageGated() then merely JOINS
  // that dead popup. pollSession() calls this after every refresh of the
  // flag: a login prompt still pending while bootstrap is needed can never
  // succeed, so leave for the bootstrap form instead.
  function kcBootstrapRedirectIfPromptOpen() {
    if (lastKnownBootstrapNeeded && pendingLogin) kcRedirectToBootstrap();
  }
  function ensureAdminLogin(titleText) {
    if (!pendingLogin) {
      if (lastKnownBootstrapNeeded) {
        // The popup cannot bootstrap a credential; redirect instead of
        // opening it. The page is about to navigate away, so this promise
        // is never meant to resolve -- nothing left on this page depends on
        // its outcome.
        kcRedirectToBootstrap();
        pendingLogin = new Promise(function () {});
        return pendingLogin;
      }
      pendingLogin = openLoginModal(titleText).then(function (ok) {
        pendingLogin = null;
        return ok;
      });
    }
    return pendingLogin;
  }

  var hostRefusalShown = false;
  // Maps the firmware's 403 {"error":"cross_origin"|"bad_host"} bodies to one message
  // (http_auth_http.c); null for any other body. Pure; unit-tested.
  window.kcHostRefusalText = function (body) {
    if (body && (body.error === 'cross_origin' || body.error === 'bad_host')) {
      return 'The controller refused this request because of the address it was opened ' +
        'from. Open the controller by its IP address or <name>.local and try again.';
    }
    return null;
  };

  // Same guidance for a refusal body that arrives as raw text (login/bootstrap/forgot/reset
  // use nativeFetch and read text); null when it is not a host/origin refusal.
  window.kcHostRefusalFromText = function (text) {
    try { return window.kcHostRefusalText(JSON.parse(text)); } catch (e) { return null; }
  };

  // Client-side mirror of web_auth_password_check() (persist/web_auth_store.c) for the
  // forgot-password flow: /api/auth/reset spends its one-time token on a request that passes
  // the strength rule, and answers a weak password with the same generic 400 as a bad token,
  // so the page must refuse a weak password BEFORE the POST to keep the token usable (web
  // batch W1). Returns a message, or null when the password passes. The AP SSID/passphrase
  // equality rule is board-side only. Length is UTF-8 bytes, like the firmware's strlen.
  window.kcResetPasswordProblem = function (pw, username) {
    var bytes = (typeof TextEncoder !== 'undefined') ? new TextEncoder().encode(pw).length : pw.length;
    if (bytes < 10) return 'Password too short: use at least 10 characters.';
    if (bytes > 64) return 'Password too long: use at most 64 characters.';
    if (/^[a-z]+$/.test(pw)) return 'Password cannot be all lowercase letters: add a capital, digit or symbol.';
    var low = pw.toLowerCase();
    if (low.indexOf('password') >= 0 || low.indexOf('kiln') >= 0) {
      return 'Password cannot contain "password" or "kiln".';
    }
    if (username && pw === username) return 'Password cannot be the same as the username.';
    return null;
  };

  window.fetch = function (input, init) {
    var url = (typeof input === 'string') ? input : (input && input.url) || '';
    if (isAuthExemptUrl(url)) {
      return nativeFetch(input, init);
    }
    // Review fix, 2026-09-21 (b): a Request object's body is a one-shot
    // stream -- reading it (sending the request) consumes it, so a retry
    // built from the same Request would send an empty body. clone() it
    // before the first send so the retry-after-login below still has one.
    // When `input` is a plain URL string, the body lives in `init.body`
    // instead, which nativeFetch does not consume (only the underlying
    // stream implementation would, and a plain string/FormData/URLSearchParams
    // body is not a stream), so no cloning is needed for that shape.
    var inputForRetry = input;
    if (typeof Request !== 'undefined' && input instanceof Request) {
      inputForRetry = input.clone();
    }
    // One-shot guard (b): a request built by re-entering window.fetch below
    // carries this marker so a SECOND insufficient_role 403 (e.g. the
    // freshly-logged-in account still lacks the role, or the session
    // dropped again immediately) is handed back raw instead of opening a
    // second modal and looping.
    var alreadyRetried = !!(init && init.__kcAuthRetried);
    // The AP-password HMAC scheme (X-Ota-Mac, single-use nonce) this used to
    // special-case for kcOtaAuthedFetch was retired 2026-09-29 (WEB_AUTH_PLAN.md
    // item 2b) -- an OTA-family request is now an ordinary ADMIN-tier request
    // with no nonce to go stale, so it takes the same retry-on-403 path as
    // everything else and no longer needs to opt out of it.
    var callerHandlesAuth = !!(init && init.__kcCallerHandlesAuth);
    // Decided NOW, at call time: the gesture flag only holds during the
    // event's synchronous dispatch, long gone by the time a response lands.
    var reqMethod = (init && init.method) || (input && typeof input === 'object' && input.method) || 'GET';
    var userInitiated = !!(init && init.__kcUserAction) || kcRequestIsUserInitiated(reqMethod);
    function retryOnce() {
      var retryInit = {};
      var src = init || {};
      for (var k in src) {
        if (Object.prototype.hasOwnProperty.call(src, k)) retryInit[k] = src[k];
      }
      retryInit.__kcAuthRetried = true;
      // The caller's own timeout (zones Save, 30 s) must not run while the login modal is
      // open, and its original signal may already be aborted: a caller that supplies
      // __kcAuthSignal() gets a freshly armed signal for the retry (dev web review LOW-1).
      if (typeof src.__kcAuthSignal === 'function') retryInit.signal = src.__kcAuthSignal();
      return window.fetch(inputForRetry, retryInit);
    }
    function authCancelled(prompted) {
      // Owner report, 2026-09-24: Cancel on the modal must reject the
      // pending action cleanly, distinguishably, so a caller can tell
      // "the operator declined to sign in" apart from any other failure
      // and stay quiet about it (no error toast) rather than surface the
      // raw 401/403 as if the server itself refused the request. Callers
      // that want a quiet UI already have somewhere to catch this: see
      // kc-auth-cancelled handling added alongside this change.
      var e = new Error('sign-in cancelled');
      e.name = 'AuthCancelled';
      // false: a background request refused without ever showing the modal
      // (see authPromptAllowed) -- same quiet handling for callers.
      e.prompted = prompted !== false;
      throw e;
    }
    function promptThenRetry(titleText) {
      if (!authPromptAllowed(userInitiated)) return authCancelled(false);
      if (init && typeof init.__kcOnAuthPrompt === 'function') init.__kcOnAuthPrompt();
      return ensureAdminLogin(titleText).then(function (ok) {
        if (!ok) {
          authPromptDeclined = true;
          return authCancelled(true);
        }
        return retryOnce();
      });
    }
    return nativeFetch(input, init).then(function (resp) {
      if (!alreadyRetried && !callerHandlesAuth && resp.status === 401) {
        // Owner report, 2026-09-24 (see is_page_shell_get() in
        // http_auth_http.c): no session at all no longer navigates the tab
        // away. The page itself never shows a login form or redirect on
        // load -- this is the FIRST time an unauthenticated caller learns
        // anything needs a session, and it happens only when an actual
        // action/data fetch needs one, via the SAME shared, cancelable
        // modal the insufficient-role case below uses (one modal, one
        // retry queue, `pendingLogin` singleton -- concurrent 401s and 403s
        // share it). Success retries this exact request once; Cancel
        // rejects with AuthCancelled instead of resolving to the raw 401,
        // so a caller's own .then() never mistakes "declined to sign in"
        // for a real response body to parse.
        return promptThenRetry('Sign in required');
      }
      if (!alreadyRetried && !callerHandlesAuth && resp.status === 403 &&
          resp.headers.get('X-Kiln-Auth-Reason') === 'insufficient_role') {
        // Signed in, wrong role -- offer to elevate in place and retry the
        // SAME request once on success. Cancel rejects with AuthCancelled
        // (unified with the 401 case above, 2026-09-24) rather than
        // resolving with the original 403, so both refusal shapes give
        // callers one consistent contract to catch.
        //
        // Review fix, 2026-09-21 (b), CORRECTED by review the same day:
        // the retry goes back through window.fetch (this same wrapper)
        // rather than nativeFetch so that a 401 on the retry -- the session
        // dropping again between the login and the resend -- still gets
        // the same modal treatment above instead of surfacing as a raw 401
        // body.
        //
        // What re-entry does NOT do, despite an earlier comment here saying
        // it did: kcFetchWithSafetyAck and kcOtaAuthedFetch sit ABOVE this
        // wrapper (they CALL fetch; this wrapper is the innermost layer),
        // so re-entering window.fetch cannot re-run either of them. The
        // retried request carries whatever headers the original init had --
        // the board only cares about the session cookie, so replaying the
        // same request unchanged is fine. Since the AP-password HMAC scheme
        // was retired 2026-09-29, kcOtaAuthedFetch no longer sets
        // __kcCallerHandlesAuth and an OTA-family request takes this same
        // retry path as everything else.
        // The 428/no-safety-ack path is unaffected either way:
        // kcFetchWithSafetyAck inspects whatever response this wrapper's
        // promise resolves to, retry included.
        return promptThenRetry('Administrator login required');
      }
      // F4/MED-1 refusals (cross_origin, bad_host): a 403 JSON body, no auth-reason
      // header. Tell the operator once what to do instead of a silent failed save.
      if (resp.status === 403 && !alreadyRetried && typeof resp.clone === 'function') {
        try {
          resp.clone().json().then(function (b) {
            var msg = window.kcHostRefusalText(b);
            if (msg && !hostRefusalShown) {
              hostRefusalShown = true;
              window.kcAlert(msg, { title: 'Address not accepted' });
            }
          }, function () {});
        } catch (e) { /* body unreadable: leave the raw 403 to the caller */ }
      }
      return resp;
    });
  };

  // ---- kcFetchWithSafetyAck ------------------------------------------
  //
  // One wrapper for every action the board will perform without a working
  // safety processor, but only if the operator says so: OTA updates and
  // rollbacks, backup restore, and applying a saved kiln config.
  //
  // The board answers such a request with 428 Precondition Required (see
  // ota_interlock.h's OTA_INTERLOCK_REFUSED_NEEDS_ACK) instead of the plain
  // 409 it uses for refusals that cannot be argued with -- a running firing,
  // a relay that is on, another update already going. So the rule here is narrow and
  // mechanical: 428 and only 428 gets a warning and a retry. A 409 is passed
  // straight back to the caller to report, exactly as before.
  //
  // The warning text below is duplicated from OTA_INTERLOCK_NO_SAFETY_WARNING
  // in App/drivers/net/ota_interlock.h, which is the LCD's copy of the same
  // sentence. App/test/lint_pages.js compares the two on every run, so an
  // edit to one without the other fails the check rather than shipping two
  // different descriptions of the same risk.
  var NO_SAFETY_WARNING =
    'The safety processor is not answering. Nothing independent is watching this kiln: the ' +
    'heaters may come on, or stay stuck on, with no second processor able to cut them. ' +
    'Continue anyway?';

  window.kcFetchWithSafetyAck = function (url, init) {
    init = init || {};
    return fetch(url, init).then(function (r) {
      if (r.status !== 428) return r;
      // Re-read the board's own reason and show it above the warning: the
      // 428 is always the safety link today, but quoting what the firmware
      // actually said keeps this from going stale if that ever widens.
      return r.text().then(function (reason) {
        var msg = (reason ? reason.trim() + '\n\n' : '') + NO_SAFETY_WARNING;
        return window.kcConfirm(msg).then(function (ok) {
          if (!ok) {
            // Hand back the original refusal so the caller's error path runs
            // unchanged -- declining is not a new kind of failure.
            return r;
          }
          var retry = {};
          for (var k in init) { if (Object.prototype.hasOwnProperty.call(init, k)) retry[k] = init[k]; }
          retry.headers = {};
          var src = init.headers || {};
          // init.headers may be a plain object or a Headers instance; normalise
          // to a plain object so adding one key cannot drop the others.
          if (typeof src.forEach === 'function' && !(src instanceof Array)) {
            src.forEach(function (v, k2) { retry.headers[k2] = v; });
          } else {
            for (var k3 in src) {
              if (Object.prototype.hasOwnProperty.call(src, k3)) retry.headers[k3] = src[k3];
            }
          }
          retry.headers['X-Ota-Ack-No-Safety'] = '1';
          return fetch(url, retry);
        });
      });
    });
  };

  // ---- OTA-family fetch -------------------------------------------------
  //
  // Every OTA-family mutating route (push, rollback, recovery-exit,
  // boot_guard_reset, factory_reset, cfgfs_format_confirm, sw_reset) used to
  // also require an AP-password HMAC challenge/response handshake on top of
  // ROUTE_TIER_ADMIN (CommonFW/docs/UPDATE_PROTOCOL.md section 2). That
  // scheme was retired 2026-09-29 (WEB_AUTH_PLAN.md item 2b, owner decision
  // "Retire; open when login off") -- route_tier_table.h's ADMIN tier is now
  // the only gate, the same as every other admin route, so signing a request
  // client-side no longer does anything the session cookie doesn't already
  // do. window.kcOtaAuthedFetch is kept as a thin, named call site (rather
  // than deleting it and inlining kcFetchWithSafetyAck everywhere) so a
  // future auth requirement for this route family has exactly one place to
  // land again, and so ota_page.html/settings_page.html's existing call
  // sites did not all need to change shape in the same pass that retired the
  // handshake.
  window.kcOtaAuthedFetch = function (url, init) {
    return window.kcFetchWithSafetyAck(url, init || {});
  };

  // ---- Unit preference (°C/°F) --------------------------------------
  //
  // UI_PLAN.md item 7 ("Unit parity"): the web should honour the same
  // Fahrenheit/Celsius setting the LCD uses. This USED to be a client-side,
  // localStorage-only toggle with an explicit disclaimer that it could not
  // agree with the LCD, because nothing on the board stored a unit
  // preference at all. It now does (2026-08-21): unit_pref.c (App/drivers)
  // persists the choice to NVS, GET /api/status reports it as the additive
  // "temp_unit" field ("C" or "F"), and POST /api/unit_pref (form body
  // "unit=C"/"unit=F") is the write side -- the exact same board-is-the-
  // source-of-truth model the LCD's Configuration-hub toggle uses
  // (ui_page_config.c). This module replaces the old localStorage-only
  // mechanism entirely: the device is now the one place this preference
  // lives, and a page here reflects it rather than keeping its own
  // independent copy.
  //
  // Owner decision 2026-12-05: the selected unit is used EVERYWHERE, inputs
  // included (it used to be display-only, with every input left in raw °C;
  // an owner typing a 2 °C offset into a box on an °F kiln saw 3.6 °F).
  // The board, its JSON API, backups and every POST body stay in °C: the
  // conversion happens only between a page and the person using it.
  //
  // Three kinds of temperature number, the same three unit_pref.h's
  // unit_pref_convert() uses for the LCD:
  //   'abs'   a real temperature (reading, setpoint, limit): C*9/5+32
  //   'delta' a difference (cal offset, margin, band, hysteresis): C*9/5
  //   'rate'  a delta per time (°/hr, °/min): C*9/5
  // A delta or rate converted with 'abs' gains a bogus +32, so a caller must
  // always say which kind a number is.
  //
  // Inputs: render with inputAttrs(c, kind), read back with readInput(el).
  // An input remembers the unit it was rendered in (data-tunit) and its raw
  // °C value (data-raw): an untouched field posts the stored °C exactly (no
  // C->F->C rounding drift), an edited one is converted from the unit it
  // was SHOWN in -- never from whatever the unit is by the time Save is
  // pressed. On a unit change, every such input on the page is converted in
  // place (see the kcunitchange listener after this module).
  window.kcUnit = (function () {
    // In-memory cache of the device's last-known answer -- 'c' until the
    // first successful read, matching unit_pref.c's own shipped-default
    // fallback on a fresh board. updateFromStatus() below is how a page
    // that already polls GET /api/status for its own data (main_page.html's
    // poll()) keeps this in sync for free, with no second network round trip
    // spent just on this one field.
    var cached = 'c';

    function get() {
      return cached;
    }
    // Called with the *decoded* GET /api/status JSON body (not raw text) by
    // any page that already fetches it -- see main_page.html's poll(). A
    // response with no "temp_unit" key (a firmware predating this feature)
    // leaves `cached` exactly where it was: the additive-field contract this
    // field's own comment on the firmware side documents means an old/new
    // client/firmware pairing degrades to "assume Celsius", not a throw.
    function updateFromStatus(status) {
      if (!status || typeof status.temp_unit !== 'string') return;
      var next = status.temp_unit.toLowerCase() === 'f' ? 'f' : 'c';
      if (next !== cached) {
        cached = next;
        window.dispatchEvent(new Event('kcunitchange'));
      }
    }
    // Posts the new preference to the device. Updates the in-memory cache
    // (and fires kcunitchange) optimistically -- same "assume the write
    // succeeds" convention every other settings control on these pages
    // uses -- rather than waiting on the network round trip before the UI
    // reflects the tap. A failed POST is only logged; the next
    // GET /api/status poll (via updateFromStatus above) is what would
    // correct `cached` back if the device actually rejected or failed to
    // persist it.
    // L-9: a refused/failed POST puts the displayed unit back (only pages that
    // never re-poll /api/status would otherwise keep showing the wrong unit).
    function revert(prev) {
      if (cached === prev) return;
      cached = prev;
      window.dispatchEvent(new Event('kcunitchange'));
    }
    function set(u) {
      var next = u === 'f' ? 'f' : 'c';
      var prev = cached;
      cached = next;
      window.dispatchEvent(new Event('kcunitchange'));
      fetch('/api/unit_pref', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: 'unit=' + (next === 'f' ? 'F' : 'C'),
      }).then(function (r) {
        if (r && r.ok === false) revert(prev);
      }).catch(function (err) {
        console.warn('unit preference POST failed; reverting display:', err);
        revert(prev);
      });
    }
    function isMissing(v) { return v === null || v === undefined || v === '' || isNaN(v); }
    // Celsius -> `unit` ('c'/'f', default the selected one), by kind
    // ('abs' default, 'delta', 'rate'). null/undefined/NaN pass through as
    // null so callers can keep their own "n/a" handling.
    function convert(c, kind, unit) {
      if (isMissing(c)) return null;
      c = Number(c);
      if ((unit || get()) !== 'f') return c;
      return kind === 'delta' || kind === 'rate' ? c * 9 / 5 : c * 9 / 5 + 32;
    }
    function toDisplay(c, kind) { return convert(c, kind); }
    // Inverse: a number in `unit` (default the selected one) -> Celsius.
    function fromDisplay(v, kind, unit) {
      if (isMissing(v)) return NaN;
      v = Number(v);
      if ((unit || get()) !== 'f') return v;
      return kind === 'delta' || kind === 'rate' ? v * 5 / 9 : (v - 32) * 5 / 9;
    }
    function label() { return get() === 'f' ? '°F' : '°C'; }
    // Format a Celsius value as a display string, e.g. "212.0 °F". Mirrors
    // the ".toFixed(1) + ' °C'" pattern every page used inline before this,
    // so call sites are a near-mechanical swap. `kind` as convert().
    function fmt(c, decimals, kind) {
      if (isMissing(c)) return 'n/a';
      if (decimals === undefined) decimals = 1;
      return convert(c, kind).toFixed(decimals) + ' ' + label();
    }
    // The number an input box shows: 6 significant digits, trailing zeros
    // dropped (same rule as the pages' kgR6), so -1 °C shows "-1.8" and
    // 1060 °C shows "1940", not "1939.9999999".
    function inputText(c, kind, unit) {
      var d = convert(c, kind, unit);
      return d === null ? '' : String(parseFloat(d.toPrecision(6)));
    }
    function escAttr(s) { return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;').replace(/'/g, '&#39;'); }
    // Attribute string for an <input type="number"> holding a Celsius value
    // `c` of `kind`: ' value=".." data-tkind=".." data-tunit=".." data-raw=".."
    // data-disp=".."'. A missing `c` renders an empty box (no data-raw).
    function inputAttrs(c, kind, unit) {
      kind = kind || 'abs';
      unit = unit || get();
      var t = inputText(c, kind, unit);
      var s = ' value="' + escAttr(t) + '" data-tkind="' + kind + '" data-tunit="' + unit + '"';
      if (!isMissing(c)) s += ' data-raw="' + escAttr(String(Number(c))) + '" data-disp="' + escAttr(t) + '"';
      return s;
    }
    // Same as inputAttrs() for an element built with the DOM API.
    function bindInput(el, c, kind, unit) {
      kind = kind || 'abs';
      unit = unit || get();
      var t = inputText(c, kind, unit);
      el.value = t;
      el.setAttribute('data-tkind', kind);
      el.setAttribute('data-tunit', unit);
      if (isMissing(c)) {
        el.removeAttribute('data-raw');
        el.removeAttribute('data-disp');
      } else {
        el.setAttribute('data-raw', String(Number(c)));
        el.setAttribute('data-disp', t);
      }
    }
    // An input's value in Celsius. Untouched (still shows data-disp): the
    // stored raw °C, exactly. Edited: converted from the unit the box was
    // rendered in (data-tunit), never from whatever the unit is by the time
    // Save is pressed. Empty or not a number: NaN, so the caller's own
    // required/range check decides. `kind` overrides data-tkind.
    function readInput(el, kind) {
      if (!el) return NaN;
      var raw = el.getAttribute('data-raw');
      var v = String(el.value).trim();
      if (raw !== null && v === el.getAttribute('data-disp')) return Number(raw);
      if (v === '' || !isFinite(Number(v))) return NaN;
      return fromDisplay(Number(v), kind || el.getAttribute('data-tkind') || 'abs',
                         el.getAttribute('data-tunit') || 'c');
    }
    // Re-express every bound input under `root` (default document) in the
    // selected unit, keeping what each one means in °C: an untouched box
    // keeps its raw °C, an edited one carries its typed value across. An
    // empty or invalid box only has its unit tag updated.
    function convertInputs(root) {
      root = root || (typeof document !== 'undefined' ? document : null);
      if (!root || !root.querySelectorAll) return;
      var els = root.querySelectorAll('input[data-tkind]');
      var unit = get();
      for (var i = 0; i < els.length; i++) {
        var el = els[i];
        if ((el.getAttribute('data-tunit') || 'c') === unit) continue;
        var kind = el.getAttribute('data-tkind') || 'abs';
        var raw = el.getAttribute('data-raw');
        var untouched = raw !== null && String(el.value).trim() === el.getAttribute('data-disp');
        var c = readInput(el);
        if (isNaN(c)) { el.setAttribute('data-tunit', unit); continue; }
        if (untouched) {
          bindInput(el, Number(raw), kind, unit);
        } else {
          el.value = inputText(c, kind, unit);
          el.setAttribute('data-tunit', unit);
          el.removeAttribute('data-raw');
          el.removeAttribute('data-disp');
        }
      }
    }
    // "min to max <unit>" for a range check's message; both ends in Celsius.
    function fmtRange(minC, maxC, kind) {
      return inputText(minC, kind) + ' to ' + inputText(maxC, kind) + ' ' + label();
    }
    return {
      get: get, set: set, toDisplay: toDisplay, fromDisplay: fromDisplay, label: label, fmt: fmt,
      inputText: inputText, inputAttrs: inputAttrs, bindInput: bindInput, readInput: readInput,
      convertInputs: convertInputs, fmtRange: fmtRange,
      updateFromStatus: updateFromStatus,
    };
  })();
  // OFFSETWARN: a thermocouple calibration offset is accepted from -50 to +50 C, but beyond about 25 C healthy firings end with a fault. Nothing is refused;
  // an offset over 25 C (absolute value, always judged in C: 25.0 is fine, 25.1 warns) gets a plain note beside the field and a line in the start check.
  // An offset is a temperature DIFFERENCE: it shows in the selected unit as a difference (25 C = 45 F, never 77 F). The note sits beside any input marked
  // data-caloff="1". Pure apart from the selected unit; test_cal_offset_warn.js pins the texts.
  window.kcCalOffset = (function () {
    var LIMIT_C = 25;
    function big(c) { return typeof c === 'number' && isFinite(c) && Math.abs(c) > LIMIT_C; }
    function why() {
      return 'A correction this large usually means a wrong thermocouple type, a bad connection or a thermocouple not fully in the kiln, and the firing may stop by itself.';
    }
    function lim() { return window.kcUnit.fmt(LIMIT_C, 0, 'delta'); }
    // '' when c (the offset in C) is not over the limit, else the note for the field.
    function note(c) {
      if (!big(c)) return '';
      return 'An offset of ' + window.kcUnit.fmt(c, 1, 'delta') + ' is more than ' + lim() + '. ' + why() + ' You can still save it.';
    }
    // The start check: zones (a /api/zones list, or the public list whose cal_over_c is the absolute value, present only over the limit), the profile's zone mask
    // and the thermocouple count. A zone with no thermocouple of its own (thermo_mask 0) or the safety board's one (8, its offset is another setting) is not judged.
    // Returns [{zone, c}] for the zones over the limit, c the largest absolute value kept as stored.
    function startList(zones, zoneMask, thermoCount) {
      var out = [];
      for (var zi = 0; zi < 8; zi++) {
        var z = zones && zones[zi];
        if (!z || !((zoneMask | 0) & (1 << zi))) continue;
        if (thermoCount !== undefined && thermoCount !== null && zi >= (thermoCount | 0)) continue;
        var tm = z.thermo_mask | 0;
        if (tm === 0 || tm === 8) continue;
        var c = typeof z.cal_offset_c === 'number' ? z.cal_offset_c : z.cal_over_c;
        if (big(c)) out.push({ zone: zi, c: c });
      }
      return out;
    }
    // One sentence per zone for the start popup; nameOf(zone) gives the zone's name.
    function startLines(list, nameOf) {
      return (list || []).map(function (w) {
        return nameOf(w.zone) + ': the calibration offset of ' + window.kcUnit.fmt(w.c, 1, 'delta') + ' is more than ' + lim() + '. ' + why();
      });
    }
    // Keeps the note beside every marked input current (input, unit change, and inputs added later).
    function sync(el) {
      var c = window.kcUnit.readInput(el, 'delta');
      var text = note(c);
      var n = el.nextElementSibling;
      var has = n && n.className === 'kc-caloff-note';
      if (!text) { if (has) n.parentNode.removeChild(n); return; }
      if (!has) {
        n = document.createElement('div');
        n.className = 'kc-caloff-note';
        n.setAttribute('role', 'status');
        n.style.cssText = 'color:#b45309;font-size:0.9em;margin:2px 0;max-width:42em';
        el.parentNode.insertBefore(n, el.nextSibling);
      }
      if (n.textContent !== text) n.textContent = text;
    }
    function syncAll() {
      var els = document.querySelectorAll('input[data-caloff]');
      for (var i = 0; i < els.length; i++) sync(els[i]);
    }
    if (typeof document !== 'undefined' && document.addEventListener) {
      document.addEventListener('input', function (e) { if (e.target && e.target.getAttribute && e.target.getAttribute('data-caloff')) sync(e.target); });
      document.addEventListener('change', function (e) { if (e.target && e.target.getAttribute && e.target.getAttribute('data-caloff')) sync(e.target); });
      window.addEventListener('kcunitchange', function () { setTimeout(syncAll, 0); });
      if (typeof MutationObserver !== 'undefined') {
        var pend = false;
        new MutationObserver(function () {
          if (pend) return;
          pend = true;
          setTimeout(function () { pend = false; syncAll(); }, 0);
        }).observe(document.documentElement, { childList: true, subtree: true });
      }
    }
    return { LIMIT_C: LIMIT_C, big: big, note: note, startList: startList, startLines: startLines, sync: sync, syncAll: syncAll };
  })();
  // Kiln size (setup wizard step 2, zones page): lengths follow the selected temperature unit the way temperatures do (F: inches and
  // cubic feet, C: centimeters and liters). The board stores and speaks liters only (kiln_volume_l, 0 = not entered); these helpers are
  // pure apart from reading the selected unit, and test_kiln_size.js pins them.
  window.kcKiln = (function () {
    var CM_PER_IN = 2.54, L_PER_CUFT = 28.316846592;
    var MIN_L = 1, MAX_L = 5000;
    function isF() { return window.kcUnit && window.kcUnit.get() === 'f'; }
    function lengthLabel() { return isF() ? 'in' : 'cm'; }
    function volumeLabel() { return isF() ? 'cubic feet' : 'liters'; }
    function posNum(x) { return typeof x === 'number' && isFinite(x) && x > 0; }
    // Inside size in the shown length unit -> liters. shape 'round' (round or many-sided, width = across the inside) or 'rect' (width x depth).
    function toLiters(shape, w, d, h) {
      var f = isF() ? CM_PER_IN : 1;
      if (!posNum(w) || !posNum(h) || (shape === 'rect' && !posNum(d))) return NaN;
      var cm3 = shape === 'rect' ? (w * f) * (d * f) * (h * f) : Math.PI / 4 * (w * f) * (w * f) * (h * f);
      return cm3 / 1000;
    }
    // A volume typed in the shown volume unit -> liters.
    function volumeToLiters(v) { return posNum(v) ? (isF() ? v * L_PER_CUFT : v) : NaN; }
    function litersToVolume(l) { return isF() ? l / L_PER_CUFT : l; }
    // '' when l is acceptable (0 = not entered), else plain words.
    function check(l) {
      if (l === 0) return '';
      if (typeof l !== 'number' || !isFinite(l) || l < MIN_L || l > MAX_L) {
        return 'That size does not look right. Measure the inside of the kiln, wall to wall, and enter ' +
          (isF() ? 'inches' : 'centimeters') + '. The volume must be between 1 and 5000 liters (0.04 to 177 cubic feet).';
      }
      return '';
    }
    function describe(l) {
      if (!posNum(l)) return 'not entered';
      var liters = Math.round(l * 10) / 10;
      var cuft = (Math.round(l / L_PER_CUFT * 10) / 10).toFixed(1);
      var lt = (liters >= 100 ? String(Math.round(liters)) : String(liters));
      return isF() ? 'about ' + cuft + ' cubic feet (' + lt + ' liters)' : 'about ' + lt + ' liters (' + cuft + ' cubic feet)';
    }
    // The value POSTed: liters with one decimal (what the board stores, tenths of a liter).
    function postValue(l) { return (Math.round(l * 10) / 10).toFixed(1); }
    var api = { toLiters: toLiters, volumeToLiters: volumeToLiters, litersToVolume: litersToVolume, check: check, describe: describe,
             postValue: postValue, lengthLabel: lengthLabel, volumeLabel: volumeLabel, MIN_L: MIN_L, MAX_L: MAX_L };
    // The "Kiln size (optional)" section shared by setup wizard step 2 and the zones page (ids ks*).
    function sectionHtml(curL) {
      var K = api;
      return '<div class="wfield" id="ksBox"><h4>Kiln size (optional)</h4>' +
        '<p class="hint">How big is the inside of your kiln? The controller uses this at the very start of the first autotune, before it has seen how fast ' +
        'your kiln heats, to avoid pushing too much heat in. You can skip it; autotune then uses its standard start.</p>' +
        '<p><label><input type="radio" name="ksShape" value="round" checked> Round or many-sided, loaded from the top</label><br>' +
        '<label><input type="radio" name="ksShape" value="rect"> Square or rectangular, loaded from the front</label></p>' +
        '<label for="ksW" id="ksWLabel">Width across the inside, wall to wall (<span class="ksLen">' + K.lengthLabel() + '</span>)</label>' +
        '<input type="number" id="ksW" min="0" step="any" inputmode="decimal">' +
        '<div id="ksDWrap" style="display:none"><label for="ksD">Depth, front to back (<span class="ksLen">' + K.lengthLabel() + '</span>)</label>' +
        '<input type="number" id="ksD" min="0" step="any" inputmode="decimal"></div>' +
        '<label for="ksH">Height inside (<span class="ksLen">' + K.lengthLabel() + '</span>)</label>' +
        '<input type="number" id="ksH" min="0" step="any" inputmode="decimal">' +
        '<p><label><input type="checkbox" id="ksVolChk"> I know the volume</label> ' +
        '<input type="number" id="ksVol" min="0" step="any" inputmode="decimal" disabled> <span class="ksVolU">' + K.volumeLabel() + '</span></p>' +
        '<p class="hint" id="ksOut" aria-live="polite">' + (curL > 0 ? 'Saved: ' + K.describe(curL) + '.' : 'Not entered.') + '</p>' +
        '<p class="hint" id="ksPower"></p>' +
        '<button type="button" id="ksClear">I do not know</button></div>';
    }
    /* What the operator typed -> { error: [text], extra: ['kiln_volume_l=..'] | [], liters, cleared }. nothing typed and not cleared = unchanged (omit). */
    function read(f) {
      var K = api;
      if (f.cleared) return { error: [], extra: ['kiln_volume_l=0'], liters: 0, cleared: true };
      var l;
      if (f.useVolume) {
        if (f.vol === '' || f.vol === null) return { error: [], extra: [], liters: null };
        l = K.volumeToLiters(Number(f.vol));
      } else {
        if (f.w === '' && f.h === '' && (f.shape !== 'rect' || f.d === '')) return { error: [], extra: [], liters: null };
        l = K.toLiters(f.shape, f.w === '' ? NaN : Number(f.w), f.d === '' ? NaN : Number(f.d), f.h === '' ? NaN : Number(f.h));
      }
      var msg = (typeof l === 'number' && isFinite(l)) ? K.check(l) : K.check(NaN);
      if (msg) return { error: [msg], extra: [], liters: l };
      return { error: [], extra: ['kiln_volume_l=' + K.postValue(l)], liters: l };
    }
    function wireUp(zones, powerNote) {
      var K = api;
      var st = { cleared: false };
      function val(id) { var e = document.getElementById(id); return e ? e.value : ''; }
      function fields() {
        var shapeEl = document.querySelector('input[name="ksShape"]:checked');
        var chk = document.getElementById('ksVolChk');
        return { shape: shapeEl ? shapeEl.value : 'round', w: val('ksW'), d: val('ksD'), h: val('ksH'),
                 useVolume: !!(chk && chk.checked), vol: val('ksVol'), cleared: st.cleared };
      }
      function refresh() {
        if (!document.getElementById('ksOut')) return; /* the section was re-rendered away */
        var f = fields(), out = document.getElementById('ksOut');
        document.getElementById('ksDWrap').style.display = (f.shape === 'rect' && !f.useVolume) ? '' : 'none';
        ['ksW', 'ksH', 'ksD'].forEach(function (id) { var e = document.getElementById(id); if (e) e.disabled = f.useVolume; });
        document.getElementById('ksVol').disabled = !f.useVolume;
        var r = read(f);
        if (r.error.length) out.textContent = r.error[0];
        else if (r.liters) out.textContent = 'That is ' + K.describe(r.liters) + '.';
        else if (st.cleared) out.textContent = 'Will be cleared when you save.';
        var unitSp = document.getElementsByClassName('ksLen'); for (var i = 0; i < unitSp.length; i++) unitSp[i].textContent = K.lengthLabel();
        var vu = document.getElementsByClassName('ksVolU'); for (var j = 0; j < vu.length; j++) vu[j].textContent = K.volumeLabel();
      }
      var pw = document.getElementById('ksPower');
      var sumW = 0, all = (zones || []).length > 0;
      (zones || []).forEach(function (z) { if (z && z.coil_power_w > 0) sumW += z.coil_power_w; else all = false; });
      pw.textContent = all ? 'Heater power: ' + (Math.round(sumW / 100) / 10) + ' kW (from your zone settings).'
        : powerNote ? powerNote : 'Heater power is not set per zone here. The kiln size is used when each zone\'s heater power is entered on the Zones page, or when the whole kiln\'s power is set on the Safety commissioning page (the controller uses whichever it finds).';
      ['ksW', 'ksD', 'ksH', 'ksVol', 'ksVolChk'].forEach(function (id) {
        var e = document.getElementById(id); if (e) { e.addEventListener('input', function () { st.cleared = false; refresh(); }); e.addEventListener('change', function () { st.cleared = false; refresh(); }); }
      });
      Array.prototype.forEach.call(document.querySelectorAll('input[name="ksShape"]'), function (e) { e.addEventListener('change', refresh); });
      document.getElementById('ksClear').addEventListener('click', function () {
        st.cleared = true;
        ['ksW', 'ksD', 'ksH', 'ksVol'].forEach(function (id) { document.getElementById(id).value = ''; });
        refresh();
      });
      // A unit flip relabels the boxes; the typed numbers must follow (inches <-> cm, cubic feet <-> liters) or the volume changes 16x / 28x.
      var lastF = (window.kcUnit && window.kcUnit.get() === 'f');
      function convertTyped() {
        var nowF = (window.kcUnit && window.kcUnit.get() === 'f');
        if (nowF === lastF) return;
        lastF = nowF;
        function conv(id, factor) {
          var e = document.getElementById(id); if (!e || e.value === '') return;
          var v = Number(e.value); if (!isFinite(v)) return;
          e.value = String(Math.round(v * factor * 1000) / 1000);
        }
        ['ksW', 'ksD', 'ksH'].forEach(function (id) { conv(id, nowF ? 1 / 2.54 : 2.54); });
        conv('ksVol', nowF ? 1 / L_PER_CUFT : L_PER_CUFT);
      }
      window.addEventListener('kcunitchange', function () { convertTyped(); refresh(); });
      return function () { return fields(); };
    }
    api.sectionHtml = sectionHtml; api.read = read; api.wireUp = wireUp;
    return api;
  })();
  // A unit change (the settings toggle, a status poll, or the first
  // /api/status read landing after a page already rendered its inputs in
  // the °C default) converts every bound input in place, so what a box
  // shows always matches the unit label beside it.
  window.addEventListener('kcunitchange', function () { window.kcUnit.convertInputs(); });

  // The °C/°F toggle. Injected rather than written into twelve *_page.html
  // files -- same "app.js injects its own chrome" pattern used for the
  // banner and stop bar below.
  //
  // 2026-08-21, second pass (owner request "move the Fahrenheit/Celsius and
  // theme selection to the settings pages"): this button used to be built on
  // every page and inserted into the topbar next to #themeBtn. It is a
  // display preference, not per-page chrome, so it is now built ONLY on a
  // page that offers a #kcDisplayPrefs container -- settings_display_page.html
  // (moved there off settings_page.html 2026-08-22, see that page's header
  // comment: the two nav-menu entries "Display" and "Reset" used to be two
  // anchors on one settings page, which made them look like the same
  // destination). Returning null elsewhere is not a loss of function: kcUnit itself still
  // loads on every page and every page still RENDERS in the selected unit;
  // only the control that changes it has moved to one place.
  //
  // The unit's source of truth is the device (unit_pref.c/NVS), so unlike
  // the theme -- which is per-browser localStorage -- a change made here is
  // visible on the LCD and in every other browser too.
  function buildUnitBtn() {
    var host = document.getElementById('kcDisplayPrefs');
    if (!host) return null;
    var el = document.createElement('button');
    el.type = 'button';
    el.className = 'kc-unit-btn kc-pref-btn';
    el.title = 'Toggle Celsius/Fahrenheit display -- persisted on the device, same setting the LCD shows (see app.js)';
    // Spelled out, not the bare "°C"/"°F" this showed as a topbar button:
    // with room for words, the settings row says both what the setting IS
    // and what tapping does, matching the LCD hub cell's own wording
    // (ui_page_config.c's units_cell_set_label()).
    function refresh() {
      el.textContent = window.kcUnit.get() === 'f'
        ? 'Units: Fahrenheit (switch to °C)'
        : 'Units: Celsius (switch to °F)';
    }
    refresh();
    // Listens rather than refreshing only on click: updateFromStatus() (from
    // this page's own poll, or from another browser tab's POST landing on
    // the device) can change `cached` without this button being the cause,
    // and the button text must not go stale in that case.
    window.addEventListener('kcunitchange', refresh);
    el.addEventListener('click', function () {
      window.kcUnit.set(window.kcUnit.get() === 'f' ? 'c' : 'f');
    });
    // nav.js has already moved #themeBtn into this same container by the
    // time this runs (deferred scripts execute in document order and nav.js
    // is listed first on every page), so inserting before it puts Units
    // above Theme; if nav.js somehow did not run, appending still lands the
    // control inside the container.
    var themeBtn = document.getElementById('themeBtn');
    if (themeBtn && themeBtn.parentNode === host) {
      host.insertBefore(el, themeBtn);
    } else {
      host.appendChild(el);
    }
    return el;
  }

  // One-time initial read on every page load, independent of whether the
  // page also polls /api/status for its own data -- a page that does not
  // (most of them; only main_page.html's poll() calls updateFromStatus()
  // itself on its own cadence) would otherwise show Celsius indefinitely.
  // Best-effort: a failed fetch here just leaves `cached` at its 'c' default,
  // same as a board with no saved preference yet.
  fetch('/api/status')
    .then(function (r) { return r.json(); })
    .then(function (status) { window.kcUnit.updateFromStatus(status); })
    .catch(function () { /* leave cached at its default -- see comment above */ });

  // ---- Connection-lost banner -----------------------------------------
  //
  // UI_PLAN.md item 4: "a failed fetch() leaves the last good numbers on
  // screen indefinitely -- a stale temperature that looks live is a
  // safety-relevant lie, not a cosmetic bug." This banner is the fix:
  // independent of whatever a given page's own polling does, this file
  // runs its own tiny heartbeat against /api/profile_exec (chosen because
  // it is small, already served on every page's server, and doubles as
  // the sticky-Stop data source below) and puts up an explicit banner the
  // moment that heartbeat starts failing.
  var HEARTBEAT_MIN_MS = 3000;
  var HEARTBEAT_MAX_MS = 30000; // backoff ceiling
  var FAILURES_BEFORE_BANNER = 2; // one dropped packet on a flaky Wi-Fi
                                   // link shouldn't flash the banner --
                                   // two consecutive failures is a real
                                   // outage, not noise.

  var consecutiveFailures = 0;
  var lastGoodMs = null; // Date.now() of the last successful heartbeat
  var heartbeatTimer = null;
  var bannerTickTimer = null;
  var lastExecIsAutotune = false; // the polled /api/profile_exec run is the all-zones autotune (profile_name "autotune", a built-in the executor runs)
  var lastExecState = null; // 'idle' | 'running' | 'paused' | 'faulted' | 'done' | null (unknown)
  // An all-zones autotune is active in any phase, also the relay phase where the executor is idle: GET /api/profile_exec carries it as
  // autotune_active (public, no login). Both values below are the LAST GOOD status; a failed read leaves them as they were.
  var lastAutotuneActive = false;
  var lastExecProfileId = null; // the polled run's profile_id, null until a status was read

  var bannerEl = null;
  function buildBanner() {
    var el = document.createElement('div');
    el.className = 'kc-conn-banner';
    el.setAttribute('hidden', '');
    el.textContent = 'Disconnected from kilnCtl';
    // Inserted right after the topbar (nav.js runs first -- both are
    // `defer` scripts and this file is listed after nav.js in every page's
    // <head>, so document order guarantees nav.js's init() has already run).
    // Falls back to prepending to <body> if nav.js somehow isn't present,
    // rather than throwing and killing the rest of app.js.
    var topbar = document.querySelector('.kc-topbar');
    if (topbar && topbar.parentNode) {
      topbar.parentNode.insertBefore(el, topbar.nextSibling);
    } else {
      document.body.insertBefore(el, document.body.firstChild);
    }
    return el;
  }

  function bannerText() {
    if (lastGoodMs === null) {
      return 'Disconnected from kilnCtl -- no successful update yet';
    }
    var ageS = Math.max(0, Math.round((Date.now() - lastGoodMs) / 1000));
    return 'Disconnected from kilnCtl -- last update ' + ageS + 's ago. ' +
           'Values on this page may be stale.';
  }

  function showBanner() {
    if (!bannerEl) return;
    bannerEl.textContent = bannerText();
    bannerEl.removeAttribute('hidden');
    document.body.classList.add('kc-stale');
    if (!bannerTickTimer) {
      // Ticks once a second purely to keep the "Ns ago" text live while
      // disconnected -- independent of the (much slower, backed-off)
      // heartbeat interval itself.
      bannerTickTimer = setInterval(function () {
        if (bannerEl && !bannerEl.hasAttribute('hidden')) {
          bannerEl.textContent = bannerText();
        }
      }, 1000);
    }
  }

  function hideBanner() {
    if (!bannerEl) return;
    bannerEl.setAttribute('hidden', '');
    document.body.classList.remove('kc-stale');
    if (bannerTickTimer) {
      clearInterval(bannerTickTimer);
      bannerTickTimer = null;
    }
  }

  // ---- Recovery-mode banner ----------------------------------------------
  //
  // Owner report, 2026-09-08 recovery-loop incident: recovery mode was
  // effectively invisible -- the LCD showed a frozen boot banner (the LVGL
  // UI task is one of the things recovery mode skips, see
  // main_bridges_bringup.c), the CONTROL UART was dead, and the config
  // filesystem silently never mounted, with nothing on the dashboard saying
  // so. Hours went into diagnosing symptoms of a state the board already
  // knew it was in. This banner sources `recovery_mode` from the ALREADY
  // GET /api/status (dashboard_status_http.c, boot_guard_is_recovery_mode());
  // /api/ota/esp/status is ADMIN-tier since 2026-10-09 (route tier review LOW-3).
  //
  // recovery_mode is decided once at boot and never changes within a boot
  // (see that handler's own doc comment), so this does not need the
  // heartbeat's 3s cadence -- polled independently, much slower, on its own
  // timer, and re-checked on visibilitychange like the heartbeat is.
  var RECOVERY_POLL_MS = 20000;
  var recoveryPollTimer = null;
  var recoveryBannerEl = null;

  // Named after what boot_guard.h / main_boot_early.c / main_bridges_bringup.c /
  // main_control_bringup.c actually do in recovery mode, read directly from
  // those files rather than assumed:
  //   - main_boot_early.c: the config filesystem (pref_cfg_fs.c bridge) is
  //     not mounted; settings come from firmware-default fallback storage.
  //   - main_bridges_bringup.c (~line 102): the LVGL/LCD UI task is not
  //     started at all -- this is also why an LCD-side version of this
  //     banner would be unreachable; see this file's own header note.
  //   - main_control_bringup.c (~line 152/160/187): profile_executor and
  //     autotune_engine are not started -- firing and autotune are both
  //     unavailable.
  var RECOVERY_BANNER_TEXT =
    'RECOVERY MODE — this board booted degraded after repeated unhealthy boots. ' +
    'The LCD display, profile executor, and autotune engine are OFF, and the config ' +
    'filesystem did not mount (settings may be running from fallback defaults). ' +
    'Firing is NOT available. A healthy boot clears this automatically on its own, ' +
    'or use "Exit recovery mode & reboot now" on the Firmware update page.';

  function buildRecoveryBanner() {
    var el = document.createElement('div');
    el.className = 'kc-recovery-banner';
    el.setAttribute('hidden', '');
    el.setAttribute('role', 'alert');
    el.textContent = RECOVERY_BANNER_TEXT;
    // No dismiss control anywhere on this element, ever -- owner constraint
    // (item 4): "must not be dismissible in a way that hides a still-active
    // recovery state on reload." A localStorage-backed "dismissed" flag
    // would do exactly that (persist across the very reload that should
    // re-show it), so this banner has no close affordance at all; it only
    // ever tracks live `recovery_mode` state from the board.
    //
    // Inserted directly ABOVE the connection-lost banner (bannerEl, built
    // just above this function) rather than independently off the topbar --
    // a board that is BOTH in recovery mode and currently unreachable
    // should show the more consequential, explanatory state first: recovery
    // mode says WHY firing/settings are degraded, the connection banner
    // only says a poll briefly failed.
    if (bannerEl && bannerEl.parentNode) {
      bannerEl.parentNode.insertBefore(el, bannerEl);
    } else {
      var topbar = document.querySelector('.kc-topbar');
      if (topbar && topbar.parentNode) {
        topbar.parentNode.insertBefore(el, topbar.nextSibling);
      } else {
        document.body.insertBefore(el, document.body.firstChild);
      }
    }
    return el;
  }

  function setRecoveryBanner(active) {
    if (!recoveryBannerEl) return;
    if (active) {
      recoveryBannerEl.removeAttribute('hidden');
    } else {
      recoveryBannerEl.setAttribute('hidden', '');
    }
    // 2026-09-08 UI aggregate review (d89256fe): the banner said "Firing is
    // NOT available" while main_page.html's #runBtn (the Start control)
    // stayed clickable -- a banner asserting a property the page does not
    // enforce is worse than no banner. Disable the control here, in
    // lockstep with the banner, rather than only warning about it; the
    // server-side enforcement is system_mode_gate.c's recovery-mode rule
    // (docs/SYSTEM_MODE_GATE.md slice 2, formerly recovery_start_
    // refusal.h). Tracked via a
    // dataset flag rather than driving runBtn.disabled directly so this
    // never fights with loadProfileList()'s own "no saved profiles" disable
    // reason (main_page.html) -- either reason alone must keep it disabled,
    // and #runBtn does not exist on every *_page.html app.js loads on, so
    // this is a no-op there.
    var runBtn = document.getElementById('runBtn');
    if (runBtn) {
      runBtn.dataset.recoveryDisabled = active ? 'true' : 'false';
      runBtn.disabled = active || runBtn.dataset.noProfiles === 'true';
    }
  }

  function pollRecoveryMode() {
    if (document.visibilityState === 'hidden') return;
    fetch('/api/status')
      .then(function (r) {
        if (!r.ok) throw new Error('http ' + r.status);
        return r.json();
      })
      .then(function (st) {
        setRecoveryBanner(!!(st && st.recovery_mode));
      })
      .catch(function () {
        // Best-effort only: a transient fetch failure here is not evidence
        // the board left recovery mode, so this deliberately leaves the
        // banner in whatever state it last confirmed rather than hiding it
        // -- the one banner on this page that must never silently drop
        // because of an unrelated network blip.
      });
  }
  // Exported (same convention as window.kcConfirm/window.kcEscapeHtml above)
  // so ui_responsive_sweep.mjs's 'recovery_shown' fixture and
  // test_recovery_banner.js can drive the SAME function the poll success
  // path calls, rather than a hand-built substitute that could drift from
  // the real show/hide logic.
  window.setRecoveryBanner = setRecoveryBanner;

  // ---- Setup-wizard OFFER banner -----------------------------------------
  //
  // SETUP_WIZARD.md: "OFFER the wizard rather than forcing a redirect"
  // -- an owner decision in force for the whole plan. This polls the same
  // GET /api/readiness the /readiness and /setup pages already poll (no new
  // endpoint, no new JSON field -- same "reuse, spend no json_cap headroom"
  // shape as pollRecoveryMode() above) and shows a low-key banner linking to
  // /setup whenever any item reads not_done. cannot_yet is deliberately NOT
  // included here: several items are cannot_yet purely because an earlier
  // item hasn't been answered yet (readiness_http.c's own gating), so
  // counting those too would just restate the same not_done item twice.
  // deliberately_off is excluded on purpose too -- that is a legitimate,
  // already-made choice (e.g. ct_installed = no), not something to nag about.
  //
  // Never on /setup itself -- an operator already on the wizard does not
  // need the wizard advertised to them.
  var SETUP_OFFER_POLL_MS = 20000;
  var setupOfferPollTimer = null;
  var setupBannerEl = null;
  var setupBannerDismissed = false; // session-local only; see theme.css's comment on why

  function buildSetupBanner() {
    var el = document.createElement('div');
    el.className = 'kc-setup-banner';
    el.setAttribute('hidden', '');
    el.setAttribute('role', 'status');
    var text = document.createElement('span');
    text.textContent = 'Setup is not finished yet. ';
    var link = document.createElement('a');
    link.href = '/setup';
    link.textContent = 'Open the setup wizard';
    var dismiss = document.createElement('button');
    dismiss.type = 'button';
    dismiss.textContent = 'Dismiss';
    dismiss.setAttribute('aria-label', 'Dismiss setup reminder for this page load');
    dismiss.addEventListener('click', function () {
      setupBannerDismissed = true;
      setSetupBanner(false);
    });
    el.appendChild(text);
    el.appendChild(link);
    el.appendChild(dismiss);
    // Same insertion precedence rule as buildRecoveryBanner(): more
    // consequential state (recovery mode, then connection-lost) renders
    // above this -- an incomplete setup is real but never urgent enough to
    // outrank either of those, so this always inserts BELOW them (directly
    // above the rest of the page's content) rather than at the very top.
    if (recoveryBannerEl && recoveryBannerEl.parentNode) {
      recoveryBannerEl.parentNode.insertBefore(el, recoveryBannerEl.nextSibling);
    } else if (bannerEl && bannerEl.parentNode) {
      bannerEl.parentNode.insertBefore(el, bannerEl.nextSibling);
    } else {
      var topbar = document.querySelector('.kc-topbar');
      if (topbar && topbar.parentNode) {
        topbar.parentNode.insertBefore(el, topbar.nextSibling);
      } else {
        document.body.insertBefore(el, document.body.firstChild);
      }
    }
    return el;
  }

  function setSetupBanner(active) {
    if (!setupBannerEl) return;
    if (active && !setupBannerDismissed) {
      setupBannerEl.removeAttribute('hidden');
    } else {
      setupBannerEl.setAttribute('hidden', '');
    }
  }

  function pollSetupOffer() {
    if (document.visibilityState === 'hidden') return;
    if (window.location.pathname === '/setup') return; // never advertise the wizard to itself
    fetch('/api/readiness')
      .then(function (r) {
        if (!r.ok) throw new Error('http ' + r.status);
        return r.json();
      })
      .then(function (body) {
        var items = (body && body.items) || [];
        var incomplete = items.some(function (it) { return it && it.status === 'not_done' && it.class !== 'runtime'; });
        setSetupBanner(incomplete);
      })
      .catch(function () {
        // Best-effort, same convention as pollRecoveryMode(): a transient
        // fetch failure never hides a banner that was already correctly
        // shown, and never fabricates one either -- it just leaves the last
        // known state alone.
      });
  }
  // Exported for the same reason window.setRecoveryBanner is: a test can
  // drive the actual show/hide function rather than a hand-built stand-in.
  window.setSetupBanner = setSetupBanner;

  // ---- Sticky Stop -----------------------------------------------------
  //
  // UI_PLAN.md item 2: a fixed Stop control on every page, not just the
  // dashboard, active only while a profile is running -- "a user deep in
  // the zones page today must navigate home first." /api/profile_exec's
  // `state` field is exactly main_page.html's own trigger for showing its
  // in-page Stop button, reused here unchanged.
  //
  // Confirm-on-Stop: per the owner's 2026-08-20 instruction, Start and
  // Stop both require confirmation today, on both surfaces -- the LCD
  // (see App/drivers/ui/ui_confirm.c, which gained confirm dialogs for Start
  // and Stop the same day) and the web (main_page.html's stopBtn handler,
  // and this sticky bar, both confirm before stopping).
  // 2026-09-01 follow-up (owner, confirmed live on the board: "the stop
  // firing button may have stayed red even after the firing was done" --
  // state=3/DONE, all zones duty 0.00/relay off, yet the sticky bar still
  // showed the red STOP FIRING control). Root cause: STOPPABLE_STATES used
  // to include 'faulted'/'done', so this bar rendered the SAME red "STOP
  // FIRING" button (with the SAME "this aborts the run in progress" confirm
  // text) for a run that had already ended with every relay off as for one
  // still actively heating -- an operator glancing at the screen cannot
  // tell a completed run from a live one, and the safe misreading of that
  // screen is "something is still heating," which is wrong.
  //
  // The real executor states (profile_executor.h's profile_exec_state_t,
  // READ-ONLY -- another agent owns that file): IDLE, RUNNING, PAUSED,
  // DONE ("ran to completion; relays off"), FAULTED ("a GLOBAL thermal
  // guard tripped ... stays here until profile_executor_halt() explicitly
  // acknowledges it"). Mapped to exactly two DIFFERENT affordances, never
  // the same button:
  //   RUNNING/PAUSED -- STOPPABLE: heat may genuinely be on right now,
  //     Stop is a real abort-in-progress action, stays red.
  //   DONE/FAULTED   -- ACKNOWLEDGEABLE: relays are already off (DONE's own
  //     doc comment says so outright; FAULTED's guard trip already forced
  //     them off too) -- there is nothing left TO stop. The action is
  //     clearing the finished/faulted run so the picker reappears, worded
  //     and coloured accordingly (never red+"STOP FIRING").
  //   IDLE -- neither; the whole bar hides, as it always did.
  //
  // Both buttons end up calling the SAME /api/profile_exec/stop endpoint
  // (profile_executor_halt() in profile_executor.c, READ-ONLY, confirmed by
  // reading its actual implementation -- not just its header comment, which
  // only names "running/paused/faulted" and doesn't say what it does from
  // DONE): halt() treats every non-IDLE state uniformly (force relays off --
  // a genuine no-op on a DONE run where they're already off -- then
  // s_exec.state = PROFILE_EXEC_IDLE). A separate-looking endpoint,
  // /api/profile_exec/ack_last_run, exists too, but its own handler doc
  // comment says plainly it "does not touch the executor, the relays, or
  // any live firing" -- it dismisses the BOOT-CROSSING previous-run
  // breadcrumb (run_state.h, TODO.md 6A.3), a different concept from this
  // bar's live current-session state. It is NOT a substitute for halt()
  // here; the ack button below still posts to /api/profile_exec/stop, just
  // dressed as what it actually is for DONE/FAULTED: an acknowledgement,
  // not an abort.
  var STOPPABLE_STATES = { running: true, paused: true };
  var ACK_STATES = { faulted: true, done: true };
  // Owner request: a button next to Start/Stop to adjust the CURRENTLY
  // RUNNING firing's dwell times/targets/ramp rates, reusing the existing
  // /live_profile page (docs/LIVE_PROFILE_EDIT.md) rather than a new
  // editor. That plan's section 10/decision 4 allows editing in RUNNING,
  // PAUSED, *and* FAULTED alike (a fault freezes heat, not the schedule) --
  // deliberately not DONE, where there is no live run left to adjust.
  var EDITABLE_STATES = { running: true, paused: true, faulted: true };

  // L-1: POST a firing control and tell the operator when it did not go through.
  // AuthCancelled (declined sign-in) stays quiet; every other failure is shown.
  // 60 s limit so a dropped Wi-Fi cannot leave the button disabled for good. The timer is stopped while the sign-in dialog of a 401 is
  // open (__kcOnAuthPrompt) and re-armed for the retry after the login (__kcAuthSignal). A timeout is an unknown result: the request may
  // have reached the board, so the message does not claim it was not sent.
  var KC_EXEC_POST_MS = 60000;
  function kcExecPost(path, btn, what) {
    var ac = null, to = null, timedOut = false;
    function stop() { if (to) clearTimeout(to); to = null; }
    function arm() {
      stop();
      ac = typeof AbortController !== 'undefined' ? new AbortController() : null;
      to = setTimeout(function () { to = null; timedOut = true; if (ac) ac.abort(); }, KC_EXEC_POST_MS);
      return ac ? ac.signal : undefined;
    }
    var init = { method: 'POST', __kcOnAuthPrompt: stop, __kcAuthSignal: arm };
    var sig = arm();
    if (sig) init.signal = sig;
    return fetch(path, init).then(function (r) {
      stop();
      btn.disabled = false;
      if (!r.ok) window.kcAlert(what + ' was NOT sent (HTTP ' + r.status + '). Check the board.');
    }).catch(function (err) {
      stop();
      btn.disabled = false;
      if (window.kcIsAuthCancelled && window.kcIsAuthCancelled(err)) return;
      if (timedOut) { window.kcAlert('No answer from the board. Check the run state.'); return; }
      window.kcAlert('No answer from the board. Check the run state.');
    });
  }

  var stopBarEl = null;
  var pauseResumeBtnEl = null;
  var ackBtnEl = null;
  var editFiringBtnEl = null;
  function buildStopBar() {
    var el = document.createElement('div');
    el.className = 'kc-stop-bar';
    el.setAttribute('hidden', '');

    // Owner request: Pause/Resume is one toggling button (not two), living
    // on the same sticky bottom bar as Stop rather than main_page.html's own
    // exec-card -- same reasoning as the Stop button's own move to this bar:
    // it must be reachable from every page, not just the dashboard.
    var pauseBtn = document.createElement('button');
    pauseBtn.type = 'button';
    pauseBtn.className = 'kc-pause-btn';
    pauseBtn.setAttribute('hidden', '');
    pauseBtn.addEventListener('click', function () {
      var action = pauseBtn.textContent === 'Resume' ? 'resume' : 'pause';
      pauseBtn.disabled = true;
      kcExecPost('/api/profile_exec/' + action, pauseBtn, action === 'resume' ? 'Resume' : 'Pause');
    });
    pauseResumeBtnEl = pauseBtn;

    var btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'kc-stop-btn';
    btn.textContent = 'STOP FIRING';
    btn.setAttribute('hidden', '');
    btn.addEventListener('click', function () {
      // Read at click time: the text must match the run being stopped. A live executor decides first (its profile id; 255 = the autotune bring-up): the
      // engine flag can still read active while a user firing that started in the engine's ending window runs, and that firing is named as a firing.
      var liveNow = lastExecState === 'running' || lastExecState === 'paused';
      var isAt = (liveNow && lastExecProfileId !== null) ? lastExecProfileId === 255 : lastAutotuneActive;
      var stopMsg = isAt
        ? 'Stop this autotune now? The heaters turn off, and everything measured so far is lost. It cannot be resumed.'
        : 'Stop this firing now? This aborts the run in progress and cannot be resumed.';
      kcConfirm(stopMsg, isAt ? { title: 'Stop autotune', okLabel: 'Stop autotune' } : undefined).then(function (ok) {
        if (!ok) return;
        // A confirmed stop is always sent. It is held back only on positive evidence in the last good status that a DIFFERENT run is active: an
        // autotune dialog against a running or paused user firing, a firing dialog against an autotune. Unknown or older state means send.
        var live = lastExecState === 'running' || lastExecState === 'paused';
        var liveId = live && lastExecProfileId !== null;
        var otherRun = isAt ? (liveId && lastExecProfileId !== 255)
                            : (liveId ? lastExecProfileId === 255 : lastAutotuneActive);
        // LOW-2: a fault or a finished run in the last good status is acknowledged by its own named button, never by this Stop. Heat could still be on
        // only while the engine is active (autotune_active: its relays); then the stop goes out, and the server (not this stale poll) keeps a faulted executor's fault when only the engine is live (L4: ack=1 is the explicit clear).
        if (!live && !lastAutotuneActive && (lastExecState === 'faulted' || lastExecState === 'done')) {
          window.kcAlert('The run has ended. Nothing was stopped.');
          return;
        }
        if (otherRun) {
          window.kcAlert('The run changed while the question was open. Nothing was stopped. Check the run state.');
          return;
        }
        btn.disabled = true;
        // One route for every phase: the executor halt ends a firing, and in an all-zones autotune it also ends the engine run (also with the executor idle).
        kcExecPost('/api/profile_exec/stop', btn, 'Stop');
      });
    });

    // The DONE/FAULTED affordance -- reuses .kc-pause-btn's box/touch-target
    // CSS (theme.css) as its base so it doesn't need a new stylesheet rule,
    // but is NEVER red: green (--ui-accent-4, "all clear") for a run that
    // reached its own planned end, amber (--ui-accent-1, "needs a look, but
    // nothing is actively happening") for one a guard aborted -- set per-
    // state in setStopOrAckState() below. Confirm text is state-specific
    // too and never mentions "aborts the run in progress", because by the
    // time this button is visible there is no run in progress left to
    // abort.
    var ackBtn = document.createElement('button');
    ackBtn.type = 'button';
    ackBtn.className = 'kc-pause-btn';
    ackBtn.setAttribute('hidden', '');
    ackBtn.addEventListener('click', function () {
      var faulted = ackBtn.dataset.acking === 'faulted';
      var msg = faulted
        ? 'Clear this fault? Heat is already off; this just returns the board to idle so a new firing can start.'
        : 'Clear this finished firing? It already completed with heat off; this just returns the board to idle so a new firing can start.';
      kcConfirm(msg).then(function (ok) {
        if (!ok) return;
        ackBtn.disabled = true;
        // L4: the explicit acknowledge flag; a bare /stop never clears a fault while the all-zones engine is still active (the server decides).
        kcExecPost('/api/profile_exec/stop?ack=1', ackBtn, 'Clear');
      });
    });
    ackBtnEl = ackBtn;

    // "Edit firing" -- next to Start/Stop per the owner's own wording. Opens
    // the existing ADMIN-tier /live_profile editor, but signs in FIRST, in
    // place, before leaving the current page: the click issues the editor's
    // own read-only status GET (/api/profile/live, ADMIN) through the
    // global fetch wrapper, which raises the shared cancelable login modal
    // on a 401/403 and retries once on success. Only then does the tab
    // navigate. Cancel leaves the operator where they were (no navigation,
    // no error text). Deliberately not a bare navigation: once every
    // non-dashboard page shell is gated behind login (owner decision
    // 2026-09-28), an unauthenticated GET /live_profile no longer gets the
    // shell -- and even while the shell is still served open, a Cancel
    // there strands the operator on an empty editor instead of the page
    // they came from. The gate itself stays the firmware's (the same /api
    // tier check the editor's own fetches meet); this only orders "sign
    // in" before "leave the page".
    var editBtn = document.createElement('button');
    editBtn.type = 'button';
    editBtn.className = 'kc-edit-firing-btn';
    editBtn.textContent = 'Edit firing';
    editBtn.setAttribute('hidden', '');
    editBtn.addEventListener('click', function () {
      editBtn.disabled = true;
      fetch('/api/profile/live', { __kcUserAction: true })
        .then(function () {
          window.location.href = '/live_profile';
        })
        .catch(function () {
          // AuthCancelled (the operator declined to sign in) stays quiet;
          // a network failure is already covered by the connection-lost
          // banner, and navigating would only fail the same way.
          editBtn.disabled = false;
        });
    });
    editFiringBtnEl = editBtn;

    el.appendChild(pauseBtn);
    el.appendChild(btn);
    el.appendChild(editBtn);
    el.appendChild(ackBtn);
    document.body.appendChild(el);
    return el;
  }

  // Shown only for running/paused -- DONE/FAULTED get the ack button
  // instead (setStopOrAckState() below), never this one.
  function setPauseResumeState(state) {
    if (!pauseResumeBtnEl) return;
    if (state === 'running') {
      pauseResumeBtnEl.textContent = 'Pause';
      pauseResumeBtnEl.removeAttribute('hidden');
    } else if (state === 'paused') {
      pauseResumeBtnEl.textContent = 'Resume';
      pauseResumeBtnEl.removeAttribute('hidden');
    } else {
      pauseResumeBtnEl.setAttribute('hidden', '');
    }
  }

  // Toggles the red Stop button vs. the green/amber Acknowledge button --
  // the two affordances this bar now offers are mutually exclusive by
  // construction (STOPPABLE_STATES and ACK_STATES don't overlap), so at
  // most one of stopBtn/ackBtn is ever visible at once, and a completed or
  // faulted run can never be mistaken for a live one at a glance.
  function setStopOrAckState(state) {
    var stopBtn = stopBarEl ? stopBarEl.querySelector('.kc-stop-btn') : null;
    if (stopBtn) {
      if (STOPPABLE_STATES[state] || (lastAutotuneActive && !ACK_STATES[state])) stopBtn.removeAttribute('hidden');
      else stopBtn.setAttribute('hidden', '');
    }
    if (!ackBtnEl) return;
    if (state === 'done') {
      ackBtnEl.textContent = 'ACKNOWLEDGE (firing complete)';
      ackBtnEl.style.background = 'var(--ui-accent-4, #5cc06e)';
      ackBtnEl.dataset.acking = 'done';
      ackBtnEl.removeAttribute('hidden');
    } else if (state === 'faulted') {
      ackBtnEl.textContent = 'ACKNOWLEDGE (firing FAULTED)';
      ackBtnEl.style.background = 'var(--ui-accent-1, #e8974e)';
      ackBtnEl.dataset.acking = 'faulted';
      ackBtnEl.removeAttribute('hidden');
    } else {
      ackBtnEl.setAttribute('hidden', '');
    }
  }

  // Independent of setStopOrAckState()'s Stop/Ack toggle -- EDITABLE_STATES
  // (running/paused/faulted) overlaps both STOPPABLE_STATES and the faulted
  // half of ACK_STATES, so this button can be visible alongside either of
  // the other two, never alone. 'done' hides it (the bar stays up with only
  // the ACKNOWLEDGE button: no live run is left to edit), as does 'idle'.
  // Also hidden on /live_profile itself, where it would only reload the
  // editor and discard any field the operator had not submitted yet.
  function setEditFiringVisible(state) {
    if (!editFiringBtnEl) return;
    if (EDITABLE_STATES[state] && window.location.pathname !== '/live_profile') {
      editFiringBtnEl.removeAttribute('hidden');
    }
    else editFiringBtnEl.setAttribute('hidden', '');
  }

  function setStopBarVisible(visible) {
    if (!stopBarEl) return;
    var wasHidden = stopBarEl.hasAttribute('hidden');
    if (visible) {
      stopBarEl.removeAttribute('hidden');
    } else {
      stopBarEl.setAttribute('hidden', '');
    }
    if (wasHidden !== !visible && window.kcNav) {
      window.kcNav.updateBodyPadding();
    }
  }

  // The Stop bar is `position: fixed; bottom: 0`, so it covers whatever
  // happens to be at the bottom of the viewport. nav.js's updateBodyPadding()
  // stops it from hiding the END of the document, but it cannot help a
  // control sitting mid-page: at tablet width during a firing, the bar
  // landed squarely on the profile editor's name field, so an operator could
  // be typing into an input they could not see.
  //
  // Rather than reserve space unconditionally (which would leave a dead
  // stripe on every page for the >99% of the time no firing is stoppable),
  // move the one element that matters -- the one the operator just focused
  // -- out from under the bar. Only ever scrolls DOWN-to-UP by the overlap
  // amount, so it cannot fight a user who has deliberately scrolled
  // somewhere, and it does nothing at all when the bar is hidden.
  function keepFocusClearOfStopBar(ev) {
    if (!stopBarEl || stopBarEl.hasAttribute('hidden')) return;
    var el = ev.target;
    if (!el || typeof el.getBoundingClientRect !== 'function') return;
    var barTop = stopBarEl.getBoundingClientRect().top;
    var rect = el.getBoundingClientRect();
    // 8px of breathing room so the control does not end up flush against
    // the bar's border.
    var overlap = rect.bottom + 8 - barTop;
    if (overlap > 0) {
      window.scrollBy({ top: overlap, behavior: 'smooth' });
    }
  }
  document.addEventListener('focusin', keepFocusClearOfStopBar);

  // ---- Heartbeat / poll loop --------------------------------------------

  function scheduleNext(delayMs) {
    if (heartbeatTimer) clearTimeout(heartbeatTimer);
    heartbeatTimer = setTimeout(pollHeartbeat, delayMs);
  }

  function currentDelay() {
    // Linear backoff capped at HEARTBEAT_MAX_MS -- doubling would reach the
    // cap in 4 failures either way at these values, but linear is easier to
    // reason about for a human reading the failure count in the future, and
    // this isn't a hot enough path for the difference to matter.
    var delay = HEARTBEAT_MIN_MS + Math.max(0, consecutiveFailures - FAILURES_BEFORE_BANNER) * 3000;
    return Math.min(delay, HEARTBEAT_MAX_MS);
  }

  function pollHeartbeat() {
    // UI_PLAN.md item 3's "polling pauses on document.visibilityState ===
    // 'hidden'" applies here too, even though this isn't the consolidated
    // poller item 3 describes -- a phone left on a bench with the screen
    // off shouldn't keep this heartbeat running either. Re-checked on the
    // visibilitychange listener below so a backgrounded tab doesn't have to
    // wait out its current timer to stop.
    if (document.visibilityState === 'hidden') {
      scheduleNext(HEARTBEAT_MIN_MS);
      return;
    }
    fetch('/api/profile_exec')
      .then(function (r) {
        if (!r.ok) throw new Error('http ' + r.status);
        return r.json();
      })
      .then(function (st) {
        consecutiveFailures = 0;
        lastGoodMs = Date.now();
        hideBanner();
        lastExecState = st && st.state;
        lastExecIsAutotune = !!(st && Number(st.profile_id) === 255); /* profile_id 255 = PROFILE_EXEC_AT_PROFILE_ID; a user profile may carry any name */
        lastExecProfileId = st && st.profile_id != null ? Number(st.profile_id) : null;
        lastAutotuneActive = !!(st && st.autotune_active === true);
        setStopBarVisible(!!(lastExecState && (STOPPABLE_STATES[lastExecState] || ACK_STATES[lastExecState])) || lastAutotuneActive);
        setPauseResumeState(lastExecState);
        setStopOrAckState(lastExecState);
        setEditFiringVisible(lastExecState);
        scheduleNext(HEARTBEAT_MIN_MS);
      })
      .catch(function () {
        consecutiveFailures++;
        if (consecutiveFailures >= FAILURES_BEFORE_BANNER) {
          showBanner();
        }
        scheduleNext(currentDelay());
      });
  }

  // 2026-09-01, owner report ("pause/firing buttons cover the last page
  // button" on the reset page, phone): setStopBarVisible() above only
  // re-measures the bar when it transitions hidden<->shown, on the
  // assumption that the bar's HEIGHT is otherwise constant. It isn't --
  // setStopOrAckState()/setPauseResumeState() swap which of the three
  // buttons are visible (pause+stop while running, just the ack button
  // once done/faulted) without ever hiding the bar itself, and at a narrow
  // phone width the different button combinations can wrap onto a second
  // line, changing the bar's real offsetHeight out from under a padding
  // value that was computed for the first-line height. A ResizeObserver on
  // the bar itself is the one mechanism that is right by construction for
  // every cause of a height change -- visibility toggling, button swaps,
  // text reflow from a viewport resize, even a future page-local CSS
  // override of --ui-touch -- rather than this file having to remember to
  // call updateBodyPadding() from every place that might change the bar's
  // rendered size. Falls back to doing nothing extra on a browser without
  // ResizeObserver; the explicit calls in setStopBarVisible() still cover
  // the show/hide transition there, just not a same-visibility content
  // change.
  function observeStopBarHeight(bar) {
    if (!window.ResizeObserver || !window.kcNav) return;
    var ro = new ResizeObserver(function () {
      window.kcNav.updateBodyPadding();
    });
    ro.observe(bar);
  }

  // ---- Session inactivity lock (WEB_AUTH_PLAN.md section 8) --------------
  //
  // Convenience only -- the SERVER is what actually expires the session
  // (http_session_iface.c's http_auth_session_status()/_touch(), which
  // re-validates on every call so an expired session can never be revived
  // just because a client keeps calling in). This widget polls the passive
  // GET /api/auth/session status route (deliberately ROUTE_TIER_OPEN on the
  // server so the poll itself never counts as activity -- see
  // http_auth_decision_counts_as_activity()), shows a small non-blocking
  // "stay unlocked" prompt in the final window the server reports, and
  // returns to the Dashboard ("/") -- not /login, per the plan's own
  // wording -- once the server reports the session is actually gone. A
  // client that ignores this prompt, or has JS disabled entirely, is still
  // refused by the server on its next USER/ADMIN request regardless.
  var SESSION_POLL_MS = 5000;
  var sessionPollTimer = null;
  var lockPromptEl = null;
  var lastKnownRole = null; // null until the first successful poll

  function buildLockPrompt() {
    var el = document.createElement('div');
    el.className = 'kc-lock-prompt';
    el.setAttribute('hidden', '');
    el.setAttribute('role', 'alert');
    var msg = document.createElement('span');
    msg.textContent = 'Your session is about to lock from inactivity.';
    var btn = document.createElement('button');
    btn.type = 'button';
    btn.textContent = 'Stay unlocked';
    btn.addEventListener('click', function () {
      fetch('/api/auth/session/extend', { method: 'POST' })
        .then(function () {
          el.setAttribute('hidden', '');
          pollSession(); // re-poll immediately so the countdown reflects the extension
        })
        .catch(function () {
          // Extend failed (e.g. the session already expired underneath the
          // click) -- leave the prompt up; the next regular poll reconciles
          // against the server's real state either way.
        });
    });
    el.appendChild(msg);
    el.appendChild(btn);
    document.body.appendChild(el);
    return el;
  }

  // Owner decision, 2026-09-28: an unauthenticated web user may only VIEW
  // the dashboard(s) -- every other page requires login, via the existing
  // cancelable login pop-up, never a separate "authentication required"
  // page. The server still serves every page's static shell unauthenticated
  // (is_page_shell_get() in http_auth_http.c -- harmless, since the shell
  // carries no per-caller data and every real data/action route is gated at
  // the /api/ layer), so this is a client-side proactive gate reusing that
  // same login-modal machinery rather than a new server-rendered page.
  // Tested by test_page_login_gate.js (extracted from the next line through
  // pollSession()).
  // Paths reachable with no login at all: the dashboard itself, /login, and
  // the Wi-Fi provisioning/AP-setup flow's own pages (a device with no
  // credential yet, or on the AP network, must be able to get online before
  // any session can exist).
  var OPEN_WITHOUT_LOGIN_PATHS = {
    '/': true,
    '/login': true,
    '/status': true
  };
  // Owner decision 2026-09-28: /wifi (and its own page's JSON fetches,
  // /scan and /networks, though those are never top-level navigations this
  // pathname check would see) stay open with no login ONLY while the board
  // is unprovisioned -- matching the server-side ROUTE_TIER_WIFI_SETUP gate
  // (route_tier_table.h). Checked separately from OPEN_WITHOUT_LOGIN_PATHS,
  // which is unconditional, since this one depends on live board state read
  // from GET /status (ROUTE_TIER_OPEN, unconditionally reachable, and the
  // one route that already reports wifi_prov_get_state() as its "state"
  // field) rather than the path alone.
  var WIFI_SETUP_PATHS = { '/wifi': true, '/scan': true, '/networks': true };
  var pageGateChecked = false;
  function maybeGateThisPage(role) {
    if (pageGateChecked) return;
    pageGateChecked = true;
    if (OPEN_WITHOUT_LOGIN_PATHS[window.location.pathname]) return;
    if (WIFI_SETUP_PATHS[window.location.pathname]) {
      pageGateChecked = false; // let the async /status read decide, below
      fetch('/status')
        .then(function (r) { return r.ok ? r.json() : null; })
        .then(function (st) {
          if (pageGateChecked) return; // a second poll already resolved this
          pageGateChecked = true;
          if (st && st.state === 'unprovisioned') return; // captive-portal setup: no gate
          maybeGateThisPageGated(role);
        })
        .catch(function () {
          // Could not confirm unprovisioned -- fail closed, same as any
          // other network error here: gate the page rather than assume the
          // open case.
          if (pageGateChecked) return;
          pageGateChecked = true;
          maybeGateThisPageGated(role);
        });
      return;
    }
    maybeGateThisPageGated(role);
  }

  function maybeGateThisPageGated(role) {
    // role === 'admin' covers both a real admin session and section 11's
    // auth-off collapse (role always reports 'admin' when web auth is
    // disabled) -- in either case the page needs no gate. A 'user' session
    // is also allowed through: it's still a real login, and any action the
    // page itself cannot perform is refused by the /api/ tier check as
    // usual.
    if (role === 'admin' || role === 'user') return;
    // The page's own first data fetch has usually already 401'd and raised
    // the modal through the fetch wrapper by the time this poll answers.
    // Join THAT login (ensureAdminLogin()'s pendingLogin singleton) rather
    // than calling openLoginModal() a second time: two concurrent opens of
    // the one shared modal DOM each attach their own submit handler, so a
    // single Log in click would POST /api/auth/login twice (doubling the
    // lockout ladder's failure count on a wrong password). If the operator
    // already declined that modal, go straight back to the dashboard.
    if (authPromptDeclined) {
      window.location.href = '/';
      return;
    }
    ensureAdminLogin('Sign in required').then(function (ok) {
      if (!ok) {
        authPromptDeclined = true;
        window.location.href = '/';
      }
    });
  }

  // KG-01 (owner 2026-10-19): the server never serves a protected page to a
  // request without a session (http_auth_http.c send_page_gate_redirect(): 302 to
  // "/?next=<page>"), so the sign-in dialog is raised on the DASHBOARD, first,
  // and the page is only navigated to once it succeeds. Two entry points:
  //  (1) kcHandleNextParam(): the dashboard was opened with ?next=<page>
  //      (a redirect, a bookmark, a JS location change).
  //  (2) kcInitDashboardLinkGate(): a click on a link to a protected page while
  //      logged out opens the dialog before navigating; the page never loads.
  // The strict pattern is the open-redirect guard: same-origin absolute path only.
  var KC_NEXT_RE = /^\/[A-Za-z0-9_\/]*$/;
  function kcSafeNextPath(s) {
    if (typeof s !== 'string' || !KC_NEXT_RE.test(s)) return null;
    if (s === '/' || s.indexOf('//') !== -1 || s.indexOf('/api/') === 0) return null;
    return s;
  }
  // True for a same-origin link path that is a protected page (not the
  // dashboard/login, not the unprovisioned Wi-Fi setup pages, not an asset
  // or an /api/ download).
  function kcPathIsProtectedPage(path) {
    if (typeof path !== 'string' || path.charAt(0) !== '/') return false;
    if (OPEN_WITHOUT_LOGIN_PATHS[path] || WIFI_SETUP_PATHS[path]) return false;
    if (path.indexOf('/api/') === 0 || path.indexOf('.') !== -1) return false;
    return true;
  }
  var nextParamHandled = false;
  function kcHandleNextParam(role) {
    if (nextParamHandled || !kcPageIsDashboard()) return;
    nextParamHandled = true;
    var m = /[?&]next=([^&#]*)/.exec(window.location.search || '');
    if (!m) return;
    var target = null;
    try { target = kcSafeNextPath(decodeURIComponent(m[1])); } catch (e) { target = null; }
    var hash = window.location.hash || '';
    var go = function () { window.location.href = target + hash; };
    if (target) {
      if (role === 'admin' && !lastKnownBootstrapNeeded) {
        // Already signed in. Loop guard: if the server still bounced us here
        // for this very target once this tab session, do not navigate again.
        var tried = false;
        try {
          // KH-02: the guard is "target|time" and only holds for a short window, so a
          // later /?next=<same page> in this tab (bookmark) is not swallowed.
          var prev = String(window.sessionStorage.getItem('kcNextTried') || '').split('|');
          tried = prev[0] === target && (Date.now() - Number(prev[1] || 0)) < 15000;
          window.sessionStorage.setItem('kcNextTried', target + '|' + Date.now());
        } catch (e) { /* storage blocked: fall through and navigate once */ }
        if (!tried) { go(); return; }
      } else {
        // May redirect to the bootstrap form (it reads the URL, so ?next= must
        // still be present when it runs); otherwise opens the dialog.
        ensureAdminLogin('Sign in required').then(function (ok) {
          if (ok) {
            try { window.sessionStorage.removeItem('kcNextTried'); } catch (e) { /* ignore */ }
            go();
          } else {
            authPromptDeclined = true;
          }
        });
      }
    }
    try { window.history.replaceState(null, '', '/'); } catch (e) { /* ignore */ }
  }
  function kcInitDashboardLinkGate() {
    document.addEventListener('click', function (ev) {
      if (!kcPageIsDashboard() || ev.defaultPrevented) return;
      if (ev.button !== 0 || ev.ctrlKey || ev.metaKey || ev.shiftKey || ev.altKey) return;
      // Only once a poll has answered with a known signed-out/elevation-needed
      // role; before that, or while bootstrap is needed, let the navigation
      // through: the server's 302 to /?next= then reaches the same dialog
      // (or the bootstrap form) without rendering the page.
      if (lastKnownRole !== 'none' && lastKnownRole !== 'user') return;
      if (lastKnownBootstrapNeeded) return;
      var a = ev.target && ev.target.closest ? ev.target.closest('a[href]') : null;
      if (!a || (a.target && a.target !== '_self')) return;
      var u;
      try { u = new URL(a.href, window.location.href); } catch (e) { return; }
      if (u.origin !== window.location.origin || !kcPathIsProtectedPage(u.pathname)) return;
      ev.preventDefault();
      ensureAdminLogin('Sign in required').then(function (ok) {
        if (ok) window.location.href = u.pathname + u.search + u.hash;
      });
    }, true);
  }

  function pollSession() {
    if (document.visibilityState === 'hidden') {
      sessionPollTimer = setTimeout(pollSession, SESSION_POLL_MS);
      return;
    }
    fetch('/api/auth/session')
      .then(function (r) {
        if (!r.ok) throw new Error('http ' + r.status);
        return r.json();
      })
      .then(function (st) {
        var role = st && st.role;
        // Refreshed on every tick, independent of maybeGateThisPage()'s
        // once-per-load pageGateChecked latch -- ensureAdminLogin() (the
        // fetch wrapper's 401/403 retry, not only the page gate) needs the
        // current answer whenever it next runs, not just at page load.
        lastKnownBootstrapNeeded = !!(st && st.bootstrap_needed);
        kcBootstrapRedirectIfPromptOpen();
        maybeGateThisPage(role);
        kcHandleNextParam(role); // KG-01: dashboard opened via the server's page-gate 302
        // Transition from a real session to "none" -- the server has
        // actually expired it. Return to the Dashboard, per the plan's
        // wording ("the interface returns to the Dashboard"), not /login.
        if (lastKnownRole && lastKnownRole !== 'none' && role === 'none') {
          // Tell page scripts (e.g. the dashboard aux card) the session is gone
          // so they can drop admin-only controls without waiting for a reload.
          try { window.dispatchEvent(new CustomEvent('kc-logout')); } catch (e) { /* old browser */ }
          if (lockPromptEl) lockPromptEl.setAttribute('hidden', '');
          // Not over a bootstrap redirect already issued above this tick.
          if (window.location.pathname !== '/' && !kcBootstrapRedirected) {
            window.location.href = '/';
          }
        }
        lastKnownRole = role;
        var prevSessionRole = window.kcSessionRole;
        window.kcSessionRole = role; // AG-01: dashboard background polls gate on this
        if (role === 'admin' && prevSessionRole !== 'admin') {
          try { window.dispatchEvent(new CustomEvent('kc-admin-role')); } catch (e) { /* old browser */ }
        }

        // Shows/hides nav.js's Log out control for the role this poll just
        // reported -- the SAME poll response, not a second fetch, so the
        // button can never disagree with lastKnownRole above about whether a
        // session exists. auth_enabled is passed through because role alone
        // cannot distinguish a real admin session from section 11's
        // auth-off collapse (which also reports "admin"); see
        // setAuthState()'s own comment in nav.js.
        if (window.kcNav && window.kcNav.setAuthState) {
          window.kcNav.setAuthState(role, !!(st && st.auth_enabled));
        }

        if (lockPromptEl) {
          if (st && st.prompt) {
            lockPromptEl.removeAttribute('hidden');
          } else {
            lockPromptEl.setAttribute('hidden', '');
          }
        }
        sessionPollTimer = setTimeout(pollSession, SESSION_POLL_MS);
      })
      .catch(function () {
        // A transient failure here is exactly what the heartbeat's own
        // connection-lost banner already covers -- just retry on schedule.
        sessionPollTimer = setTimeout(pollSession, SESSION_POLL_MS);
      });
  }

  function init() {
    bannerEl = buildBanner();
    recoveryBannerEl = buildRecoveryBanner();
    setupBannerEl = buildSetupBanner();
    stopBarEl = buildStopBar();
    observeStopBarHeight(stopBarEl);
    buildUnitBtn();
    lockPromptEl = buildLockPrompt();
    pollHeartbeat();
    pollRecoveryMode();
    pollSetupOffer();
    kcInitDashboardLinkGate();
    pollSession();
    recoveryPollTimer = setInterval(pollRecoveryMode, RECOVERY_POLL_MS);
    setupOfferPollTimer = setInterval(pollSetupOffer, SETUP_OFFER_POLL_MS);
    document.addEventListener('visibilitychange', function () {
      if (document.visibilityState === 'visible') {
        // Coming back into view: re-poll immediately instead of waiting out
        // whatever backoff delay was in flight when it was hidden, so the
        // banner/stop-bar state can't lag a real reconnect by up to 30s.
        scheduleNext(0);
        pollRecoveryMode();
        pollSetupOffer();
      }
    });
  }

  if (document.body) {
    init();
  } else {
    document.addEventListener('DOMContentLoaded', init);
  }
})();

/* WIZDRIVE L1: one helper for every number field on every page that loads this file. A browser with a point locale reads a
 * typed or pasted comma as a thousands separator ("1,5" became 15, silently). The comma is turned into a decimal point as it
 * is typed or pasted, so what the user sees is what is sent. Text that cannot be read one way only is refused (nothing is
 * inserted), never guessed: a second decimal sign, "1,234,5", and a lone "1,234" (decimal or thousands?). A paste with both
 * signs is read with the LAST one as the decimal sign: "1,234.5" and "1.234,5" both give 1234.5.
 * kcNumberComma.fix(text, fieldHasPoint) returns the text to insert, or null to refuse. */
window.kcNumberComma = (function () {
  function fix(d, fieldHasPoint) {
    if (typeof d !== 'string' || d.indexOf(',') < 0) return d;
    d = d.replace(/^[^\d.,+-]+/, '').replace(/[^\d.,]+$/, '');   /* "2,300 \u00b0F", "$1,234", a trailing newline */
    var commas = d.split(',').length - 1, dots = d.split('.').length - 1;
    if (commas && dots) {
      var dec = d.lastIndexOf(',') > d.lastIndexOf('.') ? ',' : '.';
      var grp = dec === ',' ? '.' : ',';
      if (d.split(dec).length > 2) return null;
      var re = new RegExp('^[+-]?\\d{1,3}(\\' + grp + '\\d{3})+(\\' + dec + '\\d*)?$');
      if (!re.test(d)) return null;
      return d.split(grp).join('').replace(dec, '.');
    }
    if (commas > 1) return null;
    if (/^[+-]?[1-9]\d{0,2},\d{3}$/.test(d)) return null;
    var out = d.replace(',', '.');
    if (fieldHasPoint && out.indexOf('.') >= 0) return null;
    return out;
  }
  return { fix: fix };
})();
(function () {
  /* A number whose separator can be read two ways ("10,800": 10800 or 10.8) is never guessed. A typed comma becomes a point,
   * and when the field then reads 1 to 3 digits (not 0), a point and exactly three digits, it is marked. On leaving the field
   * it returns to the value it had when it was entered (empty stays empty) and the note stays: "Not changed. Write 10800 or
   * 10.8." A paste of that shape (comma or point, units and spaces around it allowed) is refused. A field that is empty with a
   * note showing is "pending": kcNumberComma.pending() names it, and every save of every page refuses while there is one. */
  var AMBIG = /^[+-]?[1-9]\d{0,2}\.\d{3}$/;
  var own = false;
  function advice(txt) {
    var m = /^[+-]?([1-9]\d{0,2})[.,](\d{3})$/.exec(String(txt));
    if (!m) return 'Write the number with one decimal point, for example 1234.5.';
    var dec = (m[1] + '.' + m[2]).replace(/0+$/, '').replace(/\.$/, '');
    return 'Write ' + m[1] + m[2] + ' or ' + dec + '.';
  }
  function setVal(t, v) { own = true; try { t.value = v; } finally { own = false; } }
  function note(t, msg, restored) {
    var n = t.nextElementSibling;
    if (n && n.className === 'kc-comma-note') { if (!msg) n.remove(); }
    else if (msg) {
      n = document.createElement('span');
      n.className = 'kc-comma-note'; n.setAttribute('role', 'alert'); n.style.color = '#b00020';
      t.insertAdjacentElement('afterend', n);
    }
    if (msg) {
      var two = /^Write \d+ or /.test(msg);
      n.textContent = ' ' + (restored ? 'Not changed. ' : (two ? 'That number can be read two ways. ' : '')) + msg;
      t.setAttribute('aria-invalid', 'true'); t.style.outline = '2px solid #b00020'; if (t.setCustomValidity) t.setCustomValidity(msg);
    } else { t.removeAttribute('aria-invalid'); t.style.outline = ''; if (t.setCustomValidity) t.setCustomValidity(''); }
  }
  /* L3: a value the page itself puts into the box ends the note. */
  try {
    var desc = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value');
    if (desc && desc.set) {
      Object.defineProperty(HTMLInputElement.prototype, 'value', {
        configurable: true, enumerable: desc.enumerable, get: desc.get,
        set: function (v) {
          desc.set.call(this, v);
          if (!own && this.type === 'number') { this.removeAttribute('data-kc-comma'); if (this.getAttribute('aria-invalid') === 'true') note(this, ''); }
        }
      });
    }
  } catch (x0) { /* old engine: the note then ends on the next typed input */ }
  function label(t) {
    var s = t.getAttribute('aria-label') || '';
    if (!s && t.id) { var l = document.querySelector('label[for="' + t.id + '"]'); if (l) s = l.textContent; }
    if (!s && t.closest) { var c = t.closest('label'); if (c) s = c.textContent; }
    if (!s && t.parentElement) { var p = t.parentElement.querySelector('label'); if (p) s = p.textContent; }
    s = String(s || t.name || t.id || 'a number field').replace(/\s+/g, ' ').replace(/[:*]+\s*$/, '').trim();
    return s.length > 60 ? s.slice(0, 60) : s;
  }
  /* The first number field that is empty with the "read two ways" note showing, or null. */
  window.kcNumberComma.pending = function () {
    var all = document.querySelectorAll('input[type="number"][aria-invalid="true"]');
    for (var i = 0; i < all.length; i++) {
      var n = all[i].nextElementSibling;
      if (all[i].value === '' && n && n.className === 'kc-comma-note') return all[i];
    }
    return null;
  };
  /* A plain sentence for the first pending field, or '' when there is none. */
  window.kcNumberComma.pendingText = function () {
    var t = window.kcNumberComma.pending();
    return t ? 'Not saved: the number in "' + label(t) + '" was not understood. ' + advice('') : '';
  };
  window.kcNumberComma.label = label;
  document.addEventListener('focusin', function (e) {
    var t = e.target;
    if (t && t.type === 'number') t._kcEntry = t.value;
  }, true);
  document.addEventListener('input', function (e) {
    var t = e.target;
    if (!t || t.type !== 'number') return;
    var mk = t.getAttribute('data-kc-comma');
    if (mk && AMBIG.test(t.value)) note(t, advice(t.value));
    else if (t.value) note(t, '');
  }, true);
  document.addEventListener('change', function (e) {
    var t = e.target;
    if (!t || t.type !== 'number' || !t.getAttribute('data-kc-comma')) return;
    var two = t.getAttribute('data-kc-comma') === '2';
    var msg = advice(t.value);
    var bad = two || AMBIG.test(t.value);
    t.removeAttribute('data-kc-comma');
    if (bad) {
      var back = t._kcEntry == null ? '' : t._kcEntry;
      setVal(t, back);
      t.dispatchEvent(new Event('input', { bubbles: true }));
      note(t, two ? advice('') : msg, back !== '');
    }
  }, true);
  document.addEventListener('beforeinput', function (e) {
    var t = e.target;
    if (!t || t.tagName !== 'INPUT' || t.type !== 'number') return;
    var d = e.data;
    if (typeof d !== 'string' && e.dataTransfer) { try { d = e.dataTransfer.getData('text'); } catch (x) { d = null; } }
    if (typeof d !== 'string') return;
    var pasted = d.length > 1 || (e.inputType && /paste|drop/i.test(e.inputType));
    if (pasted) {
      var core = d.replace(/^[^\d.,+-]+/, '').replace(/[^\d.,]+$/, '');
      if (/^[+-]?[1-9]\d{0,2}[.,]\d{3}$/.test(core)) { e.preventDefault(); note(t, advice(core)); return; }
    }
    if (d === '.' && t.getAttribute('data-kc-comma')) {
      if (AMBIG.test(t.value)) t.setAttribute('data-kc-comma', '2');   /* "1,234.5": the comma was a thousands sign */
      else t.removeAttribute('data-kc-comma');                        /* L10: the user types the point themself */
    }
    if (d.indexOf(',') < 0) return;
    var sel = '';
    try { sel = String(window.getSelection ? window.getSelection() : ''); } catch (x2) { sel = ''; }
    var hasPoint = String(t.value || '').indexOf('.') >= 0 && sel.indexOf('.') < 0;
    var fixed = window.kcNumberComma.fix(d, hasPoint);
    e.preventDefault();
    if (fixed === null) {
      if (d === ',' && AMBIG.test(t.value)) t.setAttribute('data-kc-comma', '2');   /* L1: a second separator; typing goes on, the number is not kept */
      note(t, advice(d.replace(/^[^\d.,+-]+/, '').replace(/[^\d.,]+$/, ''))); return;
    }
    if (d === ',') t.setAttribute('data-kc-comma', '1');
    if (!(document.execCommand && document.execCommand('insertText', false, fixed))) {
      /* L4: a number field gives no caret, and "1." reads as empty: without execCommand only a complete number into an empty
       * field is taken; anything else is refused so the point never lands at the end of other text. */
      if (String(t.value || '') === '' && /^[+-]?\d*\.?\d+$/.test(fixed)) {
        setVal(t, fixed);
        t.dispatchEvent(new Event('input', { bubbles: true }));
      } else { note(t, 'Type a decimal point instead of a comma.'); }
    }
  }, true);
})();
