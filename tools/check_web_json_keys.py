#!/usr/bin/env python3
"""check_web_json_keys.py -- every JSON field name a web page reads, or a .js test stubs, must be one the firmware writes.

WHY. Two dashboard parts were dead or wrong because the page read `total_elapsed_s` and `target_shortfall_c`, names the firmware never
sends (it sends `elapsed_s`, and nothing for a target miss), while the page tests stubbed those same names, so they passed. A reader
and its test agreeing on a name the board never sends proves nothing.

WHAT. 1. Names the firmware writes: every snake_case word (two or more parts) inside a string literal of the C sources under
firmware/KilnFW/App (tests excluded), plus the keys of tools/PcTools/config_presets/tuning_recommendations.json (the one JSON
file the page reads that is not a board answer). Over-approximate on purpose: a name that appears in a C string at all counts, so
the check has no false alarms from keys built with format helpers; it still catches a name that appears nowhere.
2. Names the pages read: `.snake_case` and `['snake_case']` in drivers/http/*.html and *.js, comments removed.
3. Names the tests stub: `snake_case:` / `'snake_case':` object-literal keys in test/*.js, comments removed.
Every name in 2 or 3 that is not in 1 fails, unless it is in ALLOW below WITH a reason. Single-word names (`state`, `zones`)
are not checked (too many are plain JavaScript); keep status fields of one word from being the only evidence of a field.
Run with --self-test to prove the extraction on a fixture. Exit 0 pass, 1 fail.
"""
import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, 'firmware', 'KilnFW', 'App')

# name -> reason. A reason is mandatory; an entry with no reason, or one that no page/test uses any more, fails the check.
ALLOW = {
    'no_relay_ok': 'page-local field the setup wizard adds to its own form copy, never read from a response',
    'tc_prev': 'page-local field the setup wizard adds to its own form copy, never read from a response',
    'tube_unanswered': 'page-local field the setup wizard adds to its own form copy, never read from a response',
    'step_id': 'setup_wizard_page.html builds its own gate-reason objects ({text, fix_url, step_id}); not a board answer',
    'qr_totp_uri_reference': 'test_qrcode_encoder.js local fixture name',
    'qr_v10_reference': 'test_qrcode_encoder.js local fixture name',
    'safety_config': 'test_unsaved_guard_pages.js local test-case label',
    'settings_display': 'test_unsaved_guard_pages.js local test-case label',
    'setup_wizard': 'test_unsaved_guard_pages.js local test-case label',
    'at_limit': 'main_page.html profile-limit summary level, computed in the page (not a board field)',
    'near_limit': 'main_page.html profile-limit summary level, computed in the page (not a board field)',
}

LIT = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
WORD = re.compile(r'[A-Za-z][A-Za-z0-9]*(?:_[A-Za-z0-9]+)+')
READ_DOT = re.compile(r'\.([a-z][a-z0-9]*(?:_[a-z0-9]+)+)\b')
READ_BR = re.compile(r"\[\s*['\"]([a-z][a-z0-9]*(?:_[a-z0-9]+)+)['\"]\s*\]")
STUB = re.compile(r"[{,]\s*['\"]?([a-z][a-z0-9]*(?:_[a-z0-9]+)+)['\"]?\s*:(?!:)")


def strip_comments(s):
    s = re.sub(r'/\*.*?\*/', ' ', s, flags=re.S)
    s = re.sub(r'<!--.*?-->', ' ', s, flags=re.S)
    return re.sub(r'(?<![:\w"\'`\\/])//[^\n]*', ' ', s)


C_TOKEN = re.compile(r'"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'|/\*.*?\*/|//[^\n]*', re.S)


def strip_c_comments(s):
    """A name quoted in a C comment is not written by the firmware. Strings and character literals are kept."""
    return C_TOKEN.sub(lambda m: m.group(0) if m.group(0)[0] in '"\'' else ' ', s)


def read(p):
    with open(p, encoding='utf-8', errors='replace') as f:
        return f.read()


def emitted(app, tuning_json):
    names = set()
    for p in glob.glob(os.path.join(app, '**', '*.[ch]'), recursive=True):
        if '/test/' in p.replace('\\', '/'):
            continue
        for m in LIT.finditer(strip_c_comments(read(p))):
            names.update(WORD.findall(m.group(1)))
    if tuning_json and os.path.exists(tuning_json):
        def walk(o):
            if isinstance(o, dict):
                for k, v in o.items():
                    names.add(k)
                    walk(v)
            elif isinstance(o, list):
                for v in o:
                    walk(v)
        walk(json.loads(read(tuning_json)))
    return names


def collect(app):
    reads, stubs = {}, {}
    http = os.path.join(app, 'drivers', 'http')
    for p in glob.glob(os.path.join(http, '*.html')) + glob.glob(os.path.join(http, '*.js')):
        s = strip_comments(read(p))
        for rx in (READ_DOT, READ_BR):
            for m in rx.finditer(s):
                reads.setdefault(m.group(1), set()).add(os.path.basename(p))
    for p in glob.glob(os.path.join(app, 'test', '*.js')):
        s = strip_comments(read(p))
        for m in STUB.finditer(s):
            stubs.setdefault(m.group(1), set()).add(os.path.basename(p))
    return reads, stubs


def check(app, tuning_json, allow=None):
    allow = ALLOW if allow is None else allow
    em = emitted(app, tuning_json)
    reads, stubs = collect(app)
    bad = []
    used = set()
    for kind, d in (('page reads', reads), ('test stubs', stubs)):
        for k in sorted(d):
            if k in em:
                continue
            if k in allow:
                used.add(k)
                continue
            bad.append("%s '%s' (%s): no C source writes this name" % (kind, k, ', '.join(sorted(d[k])[:3])))
    for k, why in allow.items():
        if not why.strip():
            bad.append("ALLOW entry '%s' has no reason" % k)
        elif k in em:
            bad.append("ALLOW entry '%s' is now written by the firmware: remove it" % k)
        elif k not in used:
            bad.append("ALLOW entry '%s' is used by no page or test: remove it" % k)
    return bad, len(em), len(reads), len(stubs)


def self_test():
    import tempfile
    d = tempfile.mkdtemp(prefix='webkeys_')
    os.makedirs(os.path.join(d, 'drivers', 'http'))
    os.makedirs(os.path.join(d, 'test'))
    open(os.path.join(d, 'drivers', 'http', 'a.c'), 'w').write('x("{\\"elapsed_s\\":%d}");')
    open(os.path.join(d, 'drivers', 'http', 'p.html'), 'w').write('<script>var a = st.elapsed_s + st.total_elapsed_s; // st.in_comment\n</script>')
    open(os.path.join(d, 'test', 't.js'), 'w').write("const st = { elapsed_s: 1, 'fake_key': 2 };")
    bad, _, _, _ = check(d, None, {})
    ok = len(bad) == 2 and any('total_elapsed_s' in b for b in bad) and any('fake_key' in b for b in bad) and not any('in_comment' in b for b in bad)
    for b in bad:
        print('  self-test saw: ' + b)
    print('self-test ' + ('PASS' if ok else 'FAIL'))
    return 0 if ok else 1


def main():
    if '--self-test' in sys.argv:
        return self_test()
    bad, ne, nr, ns = check(APP, os.path.join(ROOT, 'tools', 'PcTools', 'config_presets', 'tuning_recommendations.json'))
    print('check_web_json_keys: %d names the firmware writes, %d read by pages, %d used by test stubs' % (ne, nr, ns))
    if ne < 1500 or nr < 300 or ns < 100:
        print('FAIL: extraction found far fewer names than expected; the patterns no longer match the sources')
        return 1
    for b in bad:
        print('FAIL: ' + b)
    if bad:
        print('Fix the page/test to use the name the firmware sends, or add the name to ALLOW with a reason.')
        return 1
    print('PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main())
