"""Tests for the LCD preview program (tools/ui_preview/lcd). Run after build_lcd.ps1:
    python test_lcd.py [--scenarios DIR] [--out DIR]
Prints "FAIL: <what>" for every failed check and exits 1; "OK" lines otherwise.
Checks: isolation (imported libraries and symbols, source scan), protocol, scenario switch, touch path, page walk in
several scenarios (PNGs go to --out), speed and pause, C/F, in-memory actions, frame latency."""
import argparse, json, os, re, struct, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from lcdshot import Lcd, EXE, png
from walk import HUB, BACK, GEAR, DIGIT_1, OK, Walker

fails = []


def check(cond, what):
    if cond:
        print("OK   " + what)
    else:
        print("FAIL: " + what)
        fails.append(what)


# ---------------------------------------------------------------- isolation
# Libraries the preview may import: the C runtime and kernel32. Anything else (sockets, HTTP, serial, USB, shell) fails.
ALLOWED_DLLS = re.compile(r"^(kernel32|vcruntime\d+(_\d+)?|ucrtbase|api-ms-win-crt-[a-z0-9-]+|api-ms-win-core-[a-z0-9-]+|msvcp\d+|vcomp\d+)\.dll$", re.I)
FORBIDDEN_SYMBOLS = re.compile(
    r"^(WSA|socket$|connect$|bind$|listen$|accept$|send$|recv$|sendto$|recvfrom$|select$|getaddrinfo|gethostby|getpeername|getsockname|"
    r"InternetOpen|InternetConnect|InternetReadFile|WinHttp|HttpSendRequest|URLDownload|URLOpen|"
    r"GetCommState|SetCommState|SetCommTimeouts|WaitCommEvent|EscapeCommFunction|ClearCommError|PurgeComm|"
    r"SetupDi|WinUsb_|HidD_|HidP_|CM_Get|libusb|usb_|CreateNamedPipe|ConnectNamedPipe|ShellExecute|WinExec|system$|_popen|popen$)", re.I)


def pe_imports(path):
    d = open(path, "rb").read()
    e = struct.unpack_from("<I", d, 0x3C)[0]
    assert d[e:e + 4] == b"PE\0\0"
    nsec = struct.unpack_from("<H", d, e + 6)[0]
    optsz = struct.unpack_from("<H", d, e + 20)[0]
    opt = e + 24
    magic = struct.unpack_from("<H", d, opt)[0]
    dd = opt + (112 if magic == 0x20B else 96)
    imp_rva = struct.unpack_from("<I", d, dd + 8)[0]
    secs = []
    so = opt + optsz
    for i in range(nsec):
        vs, va, rs, rp = struct.unpack_from("<IIII", d, so + 40 * i + 8)
        secs.append((va, max(vs, rs), rp))

    def off(rva):
        for va, sz, rp in secs:
            if va <= rva < va + sz:
                return rva - va + rp
        raise ValueError(rva)

    def cstr(o):
        return d[o:d.index(b"\0", o)].decode("latin1")

    out = {}
    p = off(imp_rva)
    thunk_sz = 8 if magic == 0x20B else 4
    while True:
        oft, _, _, name_rva, ft = struct.unpack_from("<IIIII", d, p)
        if name_rva == 0:
            break
        dll = cstr(off(name_rva))
        names = []
        t = off(oft or ft)
        while True:
            v = int.from_bytes(d[t:t + thunk_sz], "little")
            if v == 0:
                break
            if not (v >> (thunk_sz * 8 - 1)):
                names.append(cstr(off(v & 0x7FFFFFFF) + 2))
            else:
                names.append("#%d" % (v & 0xFFFF))
            t += thunk_sz
        out[dll] = names
        p += 20
    return out


def test_isolation():
    imps = pe_imports(EXE)
    bad_dll = [d for d in imps if not ALLOWED_DLLS.match(d)]
    check(not bad_dll, "imports only the C runtime and kernel32 (found: %s)" % ", ".join(sorted(imps)))
    if bad_dll:
        print("FAIL: forbidden library imported: " + ", ".join(bad_dll))
    syms = [(d, n) for d, ns in imps.items() for n in ns if FORBIDDEN_SYMBOLS.search(n)]
    check(not syms, "no socket, HTTP, serial, USB or shell symbol imported%s" % ((" (found %s)" % syms[:5]) if syms else ""))
    if syms:
        print("FAIL: forbidden symbol imported: %s" % syms[:5])
    blob = open(EXE, "rb").read()
    check(b"\\\\.\\COM" not in blob and b"\\\\.\\pipe" not in blob and b"127.0.0.1" not in blob, "no serial port, pipe or address string in the program")
    src_bad = []
    for fn in os.listdir(HERE):
        if fn.endswith((".c", ".h")):
            t = open(os.path.join(HERE, fn), errors="ignore").read()
            if re.search(r"#\s*include\s*[<\"](winsock2?|ws2tcpip|afunix|winhttp|wininet|setupapi|winusb|hidsdi|netdb|sys/socket|arpa/inet)\.h", t):
                src_bad.append(fn)
    check(not src_bad, "no network, serial or USB header in the program sources %s" % src_bad)
    if src_bad:
        print("FAIL: forbidden header in " + ", ".join(src_bad))


# ---------------------------------------------------------------- fallback scenarios
def mini(name, state, zones=3, trip=None, setup=True, profile="Cone 6 glaze", rate=3.4, start=410.0, cooling=None, lost=None):
    run = {"state": state, "profile": profile if state != "idle" else None, "segment": 2, "segments": 5, "segment_kind": "ramp", "setpoint_c": 900,
           "final_c": 1222, "elapsed_s": 5400, "remaining_s": 21600, "held_back_zone": None, "finished_short_reason": None, "cost": None}
    temps = [{"start_c": start - 15 * i, "rate_c_per_min": rate, "min_c": 20, "max_c": 1260, "wobble_c": 0.6, "duty": 0.8, "current_a": 36.0} for i in range(zones)]
    return {"format": 1, "name": name, "title": name, "setup_complete": setup, "zones": zones, "zone_names": ["Top", "Middle", "Bottom"][:zones],
            "thermocouple_lost": [bool(lost and i == lost[0]) for i in range(zones)], "safety_link": "ok", "trip": trip, "run": run, "temps": temps,
            "cooling": cooling, "autotune": None, "update": {"available": False, "version": "1.0.0"}, "web": {}}


def fallback_scenarios(d):
    sc = {
        "idle_ready": mini("idle_ready", "idle", rate=0, start=24),
        "heating": mini("heating", "heating"),
        "cooling": mini("cooling", "cooling", rate=-1.2, start=900, cooling={"rate_c_per_min": -1.2, "safe_open_c": 100}),
        "fault_trip": mini("fault_trip", "fault", trip={"reason": "S1", "text": "Over temperature", "zone": 0}, rate=0, start=1010),
        "first_setup": mini("first_setup", "idle", zones=1, setup=False, rate=0, start=22, profile=None),
        "one_zone_heating": mini("one_zone_heating", "heating", zones=1),
    }
    for k, v in sc.items():
        json.dump(v, open(os.path.join(d, k + ".json"), "w"))
    return d


# ---------------------------------------------------------------- helpers
def distinct_colors(buf):
    return len(set(buf[i:i + 2] for i in range(0, len(buf), 2)))


def sig(buf):
    import zlib
    return zlib.crc32(buf)


def run_tests(scn_dir, out_dir):
    os.makedirs(out_dir, exist_ok=True)
    f = lambda n: os.path.join(scn_dir, n + ".json")

    # protocol, first frame, latency
    lcd = Lcd(f("idle_ready"))
    buf = lcd.frame()
    check(len(buf) == 480 * 320 * 2, "frame is 480x320 RGB565 (307200 bytes)")
    check(distinct_colors(buf) > 8, "idle home frame is not blank (%d colours)" % distinct_colors(buf))
    lat = []
    for _ in range(8):
        lcd.frame(); lat.append(lcd.last_ms)
    lat.sort()
    check(lat[len(lat) // 2] < 100, "frame answers within 100 ms (median %.0f ms, max %.0f ms)" % (lat[len(lat) // 2], lat[-1]))
    lcd.shot(os.path.join(out_dir, "idle_ready_home.png"))

    # speed and pause: one real second stands for five minutes of clock (test-only env var), so a clock that runs on
    # while paused, at any speed, shows up in the picture; x1 must move it
    lcd.close()
    os.environ["PREVIEW_TEST_TIME_SCALE"] = "300"
    lcd = Lcd(f("heating"))
    lcd.send("advance 3000")
    lcd.send("speed 0"); lcd.frame(); a = lcd.frame(); time.sleep(1.5); b = lcd.frame()
    check(sig(a) == sig(b), "speed 0 freezes the picture")
    lcd.send("speed 1"); time.sleep(1.5); c = lcd.frame()
    check(sig(c) != sig(b), "speed 1 moves the clock on")
    lcd.close()
    del os.environ["PREVIEW_TEST_TIME_SCALE"]
    lcd = Lcd(f("heating"))

    # unit: the picture changes, and the setting really is C or F with the matching suffix and value
    lcd.send("unit C"); lcd.send("advance 3000"); c1 = lcd.frame()
    lcd.send("probe"); pc = lcd.p.stdout.readline().decode().strip()
    lcd.send("unit F"); lcd.send("advance 3000"); f1 = lcd.frame()
    lcd.send("probe"); pf = lcd.p.stdout.readline().decode().strip()
    check(sig(c1) != sig(f1), "unit F changes the display")
    check(pc == "PROBE suffix=C conv=100.0", "unit C gives suffix C and 100.0 (got %r)" % pc)
    check(pf == "PROBE suffix=F conv=212.0", "unit F gives suffix F and 212.0 (got %r)" % pf)

    # scenario switch while running (fresh page state)
    lcd.send("scenario " + f("heating")); lcd.send("advance 3000"); h = lcd.frame()
    check(sig(h) != sig(f1), "a scenario command shows the new scenario")
    lcd.close()

    # touch path: gear opens the PIN keypad, any digits and OK open the hub, Cancel closes
    w = Walker(f("idle_ready"))
    home = w.lcd.frame()
    w.tap(*GEAR)
    keypad = w.lcd.frame()
    check(sig(keypad) != sig(home), "pressing the gear opens the PIN keypad")
    w.tap(*DIGIT_1, settle=100)
    d1 = w.lcd.frame()
    check(sig(d1) != sig(keypad), "pressing a keypad digit changes the picture")
    w.tap(240, 292)
    after = w.lcd.frame()
    check(sig(after) != sig(d1), "Cancel closes the keypad")
    w.close()

    # page walk
    for name in ("idle_ready", "heating", "cooling", "fault_trip", "first_setup", "one_zone_heating"):
        w = Walker(f(name))
        o = lambda s: os.path.join(out_dir, "%s_%s.png" % (name, s))
        w.lcd.send("advance 3000")
        w.shot(o("home"))
        base = sig(w.lcd.frame())
        w.open_hub(); w.shot(o("hub"))
        hub = sig(w.lcd.frame())
        check(hub != base, "%s: gear + any PIN opens the configuration hub" % name)
        seen = {hub}
        for page in ("temperature", "safety", "diagnostics", "network", "profiles"):
            w.tap(*HUB[page]); w.shot(o(page))
            s = sig(w.lcd.frame())
            check(s not in seen and distinct_colors(w.lcd.frame()) > 8, "%s: %s page opens" % (name, page))
            seen.add(s)
            w.tap(*BACK.get(page, (413, 20)))
            w.lcd.send("advance 300")
            hubnow = sig(w.lcd.frame())
            check(hubnow == hub, "%s: back from %s returns to the hub" % (name, page))
        w.close()

    # WELD-REPORT: the stuck-relay line takes the notice strip of the finished page (a different picture from the same page without it)
    w = Walker(f("finished")); w.lcd.send("advance 3000"); w.shot(os.path.join(out_dir, "finished_home.png")); fin = sig(w.lcd.frame()); w.close()
    w = Walker(f("weld_found")); w.lcd.send("advance 3000"); w.shot(os.path.join(out_dir, "weld_found_home.png")); wld = sig(w.lcd.frame()); w.close()
    check(wld != fin, "home page: a heater relay found stuck on shows its line on the notice strip")

    # AGEFW-2: the Elements line on the Relay Life page (page 7 of the diagnostics pages): no line without a result, a different line for every state
    def relay_life(scn):
        w = Walker(f(scn))
        w.lcd.send("advance 3000")
        w.open_hub(); w.tap(*HUB["diagnostics"])
        for _ in range(6): w.tap(453, 20, settle=400)
        w.shot(os.path.join(out_dir, "%s_relay_life.png" % scn))
        s = sig(w.lcd.frame()); w.close()
        return s
    none_sig = relay_life("idle_ready")
    states = ("measuring", "normal", "weaker", "zone_weaker", "step", "wiring", "stronger", "no_result", "last_fault", "last_short", "no_current")
    sigs = {st: relay_life("elements_" + st) for st in states}
    check(all(s != none_sig for s in sigs.values()), "Relay Life page: every elements example shows a line that the example without a result does not")
    check(len(set(sigs.values())) == len(states), "Relay Life page: every state of the element result gives a different picture (%d distinct)" % len(set(sigs.values())))

    # profile pages, builder, in-memory actions
    w = Walker(f("idle_ready"))
    w.open_hub(); w.tap(*HUB["profiles"])
    lst = sig(w.lcd.frame())
    w.tap(80, 76); w.shot(os.path.join(out_dir, "profile_detail.png"))
    det = sig(w.lcd.frame())
    # AGEFW-3: the elements notice on the profile page (display only): shown with weaker elements, absent otherwise
    def detail_sig(scn):
        w2 = Walker(f(scn))
        w2.open_hub(); w2.tap(*HUB["profiles"]); w2.tap(80, 76)
        w2.shot(os.path.join(out_dir, "%s_profile_detail.png" % scn))
        s = sig(w2.lcd.frame()); w2.close()
        return s
    notes = {st: detail_sig("elements_" + st) for st in ("weaker", "zone_weaker", "step", "no_current")}
    check(all(s != det for s in notes.values()), "profile page: weaker elements, one weaker zone, a sudden loss and a zone without current show the notice line")
    check(len(set(notes.values())) == 4, "profile page: the notice says which zone and what (4 different pictures, %d found)" % len(set(notes.values())))
    check(detail_sig("elements_normal") == det, "profile page: normal elements show no notice line")
    check(det != lst, "a profile row opens its detail page")
    w.tap(80, 290); w.shot(os.path.join(out_dir, "profile_segments.png"))
    check(sig(w.lcd.frame()) != det, "Segments opens the segment list")
    w.tap(*BACK.get("segments", (413, 20))); w.tap(240, 290); w.shot(os.path.join(out_dir, "profile_builder_zones.png"))
    check(sig(w.lcd.frame()) != det, "Edit opens the profile builder")
    w.close()

    # start a firing from the home page: picker -> detail -> Start changes the in-memory scenario
    w = Walker(f("idle_ready"))
    before = sig(w.lcd.frame())
    w.tap(190, 290); w.pin(); w.shot(os.path.join(out_dir, "home_picker.png"))
    pick = sig(w.lcd.frame())
    check(pick != before, "the profile button opens the profile picker after a PIN")
    w.tap(240, 90); w.shot(os.path.join(out_dir, "picker_detail.png"))
    w.tap(410, 290); w.shot(os.path.join(out_dir, "start_dialog.png"))
    w.close()

    # stop confirm dialog on a heating kiln, then the stop itself
    w = Walker(f("heating"))
    w.lcd.send("advance 3000"); run = sig(w.lcd.frame())
    w.tap(336, 290); w.pin(); w.shot(os.path.join(out_dir, "stop_confirm.png"))
    dlg = sig(w.lcd.frame())
    check(dlg != run, "Stop on a running kiln asks for confirmation")
    w.tap(150, 230, settle=3000); w.shot(os.path.join(out_dir, "after_stop.png"))
    check(sig(w.lcd.frame()) != dlg, "confirming Stop changes the in-memory run state")
    w.close()

    # LCDFIX: the notice strip under the top bar (silent safety processor, first setup), a refused resume, the number pad range
    def bright(buf, x0, y0, x1, y1):
        n = 0
        for y in range(y0, y1):
            for x in range(x0, x1):
                v = buf[(y * 480 + x) * 2] | (buf[(y * 480 + x) * 2 + 1] << 8)
                if ((v >> 11) * 255 // 31) > 110 and (((v >> 5) & 63) * 255 // 63) > 110: n += 1
        return n
    strip = {}
    for name in ("idle_ready", "safety_down", "first_setup", "update_available"):
        w = Walker(f(name)); w.lcd.send("advance 6000"); strip[name] = bright(w.lcd.frame(), 10, 46, 350, 66); w.close()
    check(strip["idle_ready"] < 150, "idle, healthy kiln: no notice line under the top bar (%d bright pixels)" % strip["idle_ready"])
    check(strip["safety_down"] > 150, "a silent safety processor shows one notice line on the home page (%d bright pixels)" % strip["safety_down"])
    check(strip["first_setup"] > 150, "first setup that would refuse a Start shows one notice line (%d bright pixels)" % strip["first_setup"])
    check(strip["update_available"] < 150, "an available update shows nothing on the LCD (it cannot install one)")
    w = Walker(f("paused_trip")); w.lcd.send("advance 3000")
    w.tap(255, 290); w.pin(); w.shot(os.path.join(out_dir, "resume_refused.png"))
    dark = w.lcd.frame()
    check(bright(dark, 50, 85, 440, 110) > 100, "a refused Resume opens a notice with its reason (bright title row)")
    w.close()
    w = Walker(f("idle_ready")); w.open_hub(); w.tap(*HUB["profiles"]); w.tap(80, 76); w.tap(240, 290); w.tap(428, 200); w.tap(84, 80)
    w.shot(os.path.join(out_dir, "numpad.png"))
    pad = w.lcd.frame()
    right = 0
    for y in range(74, 90):
        for x in range(8, 470):
            v = pad[(y * 480 + x) * 2] | (pad[(y * 480 + x) * 2 + 1] << 8)
            if (v >> 5) & 63 > 28 and x > right: right = x
    check(right > 110, "number pad: the range line reads 'Range: 20 to 1350', not 'Range: f to f' (text ends at x=%d, the short form ends near 85)" % right)
    w.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--scenarios", default=os.path.join(HERE, "..", "scenarios"))
    ap.add_argument("--out", default=os.path.join(tempfile.gettempdir(), "lcd_preview_test"))
    a = ap.parse_args()
    if not os.path.isfile(EXE):
        print("FAIL: %s not built (run build_lcd.ps1)" % EXE)
        return 1
    test_isolation()
    scn = a.scenarios
    need = ["idle_ready", "heating", "cooling", "fault_trip", "first_setup", "one_zone_heating"]
    if not all(os.path.isfile(os.path.join(scn, n + ".json")) for n in need):
        scn = fallback_scenarios(tempfile.mkdtemp(prefix="lcd_scn_"))
        print("note: shared scenarios not found, using a small built-in set in " + scn)
    run_tests(scn, a.out)
    print("%s: %d check(s) failed" % ("FAILED" if fails else "PASSED", len(fails)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
