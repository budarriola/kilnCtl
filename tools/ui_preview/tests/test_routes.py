"""Every route the pages call is answered, with the field names the handlers send; unknown routes are a clear 404."""
import glob
import json
import os
import re
import unittest

from _harness import PREVIEW, STATE, Server, serve

DRV = serve.DRV
ROUTE_RE = re.compile(r"""['"`](/(?:api/[A-Za-z0-9_/.\-]+|status|scan|networks|wifi|provision|forget|ip_config)[^'"`?\s]*)""")


def used_routes():
    out = {}
    files = glob.glob(os.path.join(DRV, "http", "*.html")) + glob.glob(os.path.join(DRV, "net", "*.html")) + glob.glob(os.path.join(DRV, "http", "*.js"))
    for f in files:
        with open(f, encoding="utf-8") as fh:
            text = fh.read()
        for m in ROUTE_RE.finditer(text):
            out.setdefault(m.group(1).rstrip("/"), set()).add(os.path.basename(f))
    return out


class Routes(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.s = Server()
        cls.s.request("POST", "/preview/set", json.dumps({"scenario": "idle_ready", "logged_in": True}), {"Content-Type": "application/json"})

    @classmethod
    def tearDownClass(cls):
        cls.s.close()

    def test_every_route_of_the_firmware_table_has_an_answer(self):
        missing = []
        for (method, path) in serve.TIERS:
            if method == "GET" and (path in serve.PAGE_FILES or path in serve.ASSET_FILES):
                continue
            if (method, path) not in serve.mock_api.ROUTES:
                missing.append((method, path))
        self.assertEqual(missing, [])

    def test_one_zone_autotune_start_is_refused(self):
        self.s.request("POST", "/preview/set", json.dumps({"logged_in": True}), {"Content-Type": "application/json"})
        for body in ({"scope": "zone", "zone": 0}, {"zone": 0}, {}):
            st, h, data = self.s.request("POST", "/api/autotune/start", json.dumps(body), {"Content-Type": "application/json"})
            self.assertEqual(st, 400, body)
            self.assertIn("all-zones autotune", data.decode() if isinstance(data, bytes) else data)
        self.assertNotIn(("GET", "/api/autotune/matrix"), serve.mock_api.ROUTES)

    def test_every_route_used_by_the_pages_is_answered(self):
        used = used_routes()
        self.assertGreater(len(used), 100)
        bad = []
        for path in sorted(used):
            methods = [m for (m, p) in serve.TIERS if p == path]
            if not methods:
                bad.append((path, "not in the firmware route table", sorted(used[path])))
                continue
            for m in methods:
                body = "{}" if m == "POST" else None
                url = path
                if (m, path) == ("GET", "/api/profile"):
                    url = path + "?id=0"  # the firmware answers 400 "id missing" without it
                if (m, path) == ("POST", "/api/unit_pref"):
                    body = "unit=C"  # 400 for any other value, as in the firmware
                if (m, path) == ("POST", "/api/autotune/start"):
                    body = json.dumps({"scope": "all"})  # a one-zone start is a 400 (see test_one_zone_autotune_start_is_refused)
                if (m, path) == ("POST", "/api/elements/restart"):  # refused while a firing runs, and an earlier route of this loop started one
                    self.s.request("POST", "/preview/set", json.dumps({"scenario": "idle_ready"}), {"Content-Type": "application/json"})
                self.s.request("POST", "/preview/set", json.dumps({"logged_in": True}), {"Content-Type": "application/json"})  # logout is one of the routes
                st, h, data = self.s.request(m, url, body, {"Content-Type": "application/json"} if body else None)
                if st != 200:
                    bad.append((m, path, st, sorted(used[path])))
                elif "json" in h.get("content-type", ""):
                    try:
                        json.loads(data)
                    except ValueError:
                        bad.append((m, path, "not JSON"))
        self.assertEqual(bad, [])

    def test_logged_out_gate_like_the_firmware(self):
        s = self.s
        s.request("POST", "/preview/set", json.dumps({"logged_in": False}), {"Content-Type": "application/json"})
        try:
            st, h, _ = s.request("GET", "/settings")
            self.assertEqual((st, h.get("location")), (302, "/?next=/settings"))
            st, _, _ = s.request("GET", "/api/zones")
            self.assertEqual(st, 401)
            st, _, _ = s.request("GET", "/api/status")
            self.assertEqual(st, 200)
            st, _, _ = s.request("GET", "/login")
            self.assertEqual(st, 200)
        finally:
            s.request("POST", "/preview/set", json.dumps({"logged_in": True}), {"Content-Type": "application/json"})

    def test_unknown_route_is_404(self):
        st, _, body = self.s.request("GET", "/api/does_not_exist")
        self.assertEqual(st, 404)
        self.assertIn(b"no example answer", body)

    def test_settings_saved_stay_until_restart_and_unit_follows(self):
        s = self.s
        st, _, b = s.request("POST", "/api/settings/display_power", "brightness_percent=55&keep_on_while_firing=false", {"Content-Type": "application/x-www-form-urlencoded"})
        self.assertEqual(st, 200)
        self.assertEqual(json.loads(s.request("GET", "/api/settings/display_power")[2])["brightness_percent"], 55)
        s.request("POST", "/api/unit_pref", "unit=F", {"Content-Type": "application/x-www-form-urlencoded"})
        self.assertEqual(json.loads(s.request("GET", "/api/status")[2])["temp_unit"], "F")
        s.request("POST", "/api/unit_pref", "unit=C", {"Content-Type": "application/x-www-form-urlencoded"})

    def test_run_buttons_switch_state(self):
        s = self.s
        s.request("POST", "/preview/set", json.dumps({"scenario": "idle_ready"}), {"Content-Type": "application/json"})
        get = lambda: json.loads(s.request("GET", "/api/profile_exec")[2])["state"]
        self.assertEqual(get(), "idle")
        s.request("POST", "/api/profile_exec/start", "{}", {"Content-Type": "application/json"})
        self.assertEqual(get(), "running")
        s.request("POST", "/api/profile_exec/pause", "{}", {"Content-Type": "application/json"})
        self.assertEqual(get(), "paused")
        s.request("POST", "/api/profile_exec/resume", "{}", {"Content-Type": "application/json"})
        self.assertEqual(get(), "running")
        s.request("POST", "/api/profile_exec/stop", "{}", {"Content-Type": "application/json"})
        self.assertEqual(get(), "done")

    def test_profile_detail_names_the_heating_zones(self):
        """AGEFW-3: like the kiln, a program's answer carries the zones that heat in it and their highest stated maximum (the elements notice reads both)."""
        for scen, mask in (("elements_step", 7), ("one_zone_heating", 1)):
            self.s.request("POST", "/preview/set", json.dumps({"scenario": scen, "logged_in": True}), {"Content-Type": "application/json"})
            for pid in (0, 100):
                p = json.loads(self.s.request("GET", "/api/profile?id=%d" % pid)[2])
                self.assertEqual((p["heat_zone_mask"], p["heat_zone_max_c"]), (mask, 1260.0), (scen, pid))

    def test_elements_card_data_and_measure_again(self):
        """AGEFW-2: every elements_* example reports its state in the open dashboard_public body; the others carry no key (no card); Measure again removes the result
        and is refused with the kiln's own sentence while a firing runs."""
        s = self.s
        want = {"elements_measuring": "measuring", "elements_normal": "normal", "elements_weaker": "weaker", "elements_zone_weaker": "zone_weaker",
                "elements_step": "step", "elements_no_current": "step", "elements_wiring": "wiring", "elements_stronger": "stronger", "elements_no_result": "no_result", "elements_last_fault": "normal", "elements_last_short": "normal"}
        for scen, state in want.items():
            s.request("POST", "/preview/set", json.dumps({"scenario": scen, "logged_in": False}), {"Content-Type": "application/json"})
            body = json.loads(s.request("GET", "/api/dashboard_public")[2])
            self.assertEqual(body["elements"]["state"], state, scen)
            self.assertEqual(sorted(body["elements"]), ["counted", "last_use", "needed", "percent", "stage", "state", "zone", "zones"], scen)
        for scen, use in (("elements_normal", "used"), ("elements_last_fault", "fault"), ("elements_last_short", "short")):
            s.request("POST", "/preview/set", json.dumps({"scenario": scen, "logged_in": False}), {"Content-Type": "application/json"})
            self.assertEqual(json.loads(s.request("GET", "/api/dashboard_public")[2])["elements"]["last_use"], use, scen)
        s.request("POST", "/preview/set", json.dumps({"scenario": "idle_ready"}), {"Content-Type": "application/json"})
        self.assertNotIn("elements", json.loads(s.request("GET", "/api/dashboard_public")[2]))
        s.request("POST", "/preview/set", json.dumps({"scenario": "elements_step", "logged_in": True}), {"Content-Type": "application/json"})
        st, _, b = s.request("POST", "/api/elements/restart", "", {})
        self.assertEqual(st, 200)
        after = json.loads(s.request("GET", "/api/dashboard_public")[2])["elements"]  # as the kiln (AGEFW-3 L9): "measuring 0 of 3" at once, the card stays after a reload
        self.assertEqual((after["state"], after["counted"], after["needed"], after["stage"]), ("measuring", 0, 3, 0))
        s.request("POST", "/preview/set", json.dumps({"scenario": "heating"}), {"Content-Type": "application/json"})
        st, _, b = s.request("POST", "/api/elements/restart", "", {})
        self.assertEqual(st, 409)
        self.assertIn("firing or an autotune run is under way", b.decode() if isinstance(b, bytes) else b)
        s.request("POST", "/preview/set", json.dumps({"scenario": "idle_ready"}), {"Content-Type": "application/json"})  # the next test starts from the idle example

    def test_glaze_end_scenarios_report_the_release(self):
        s = self.s
        for scen, key in (("finished_short_glaze", "live"), ("finished_short_glaze_reboot", "boot")):
            s.request("POST", "/preview/set", json.dumps({"scenario": scen}), {"Content-Type": "application/json"})
            w = json.loads(s.request("GET", "/api/profile_exec")[2])["weak_release"]
            if key == "live": self.assertEqual(w["reason"], "glaze_end")
            else: self.assertEqual(w["boot_fs"]["reason"], "glaze_end")

    def test_time_limit_scenarios_report_the_limit(self):
        s = self.s
        for scen, limit in (("time_limit_soon", 9), ("time_limit_estimate", 6), ("finished_short_limit", 36)):
            s.request("POST", "/preview/set", json.dumps({"scenario": scen}), {"Content-Type": "application/json"})
            d = json.loads(s.request("GET", "/api/profile_exec")[2])
            self.assertEqual(d["limit_h"], limit, scen)
        self.assertEqual(d["weak_release"]["reason"], "limit_end")
        s.request("POST", "/preview/set", json.dumps({"scenario": "time_limit_soon"}), {"Content-Type": "application/json"})
        st, _, _ = s.request("POST", "/api/settings/display_power", "firing_limit_h=48", {"Content-Type": "application/x-www-form-urlencoded"})
        self.assertEqual(st, 200)
        self.assertEqual(json.loads(s.request("GET", "/api/profile_exec")[2])["limit_h"], 48)
        s.request("POST", "/preview/set", json.dumps({"scenario": "idle_ready"}), {"Content-Type": "application/json"})

    def test_weld_found_scenario_reports_the_stuck_relay(self):
        s = self.s
        s.request("POST", "/preview/set", json.dumps({"scenario": "weld_found"}), {"Content-Type": "application/json"})
        self.assertEqual(json.loads(s.request("GET", "/api/profile_exec")[2])["weld"], 2)
        s.request("POST", "/preview/set", json.dumps({"scenario": "finished"}), {"Content-Type": "application/json"})
        self.assertNotIn("weld", json.loads(s.request("GET", "/api/profile_exec")[2]))

    def test_heating_warm_scenario_reports_the_joined_step(self):
        s = self.s
        s.request("POST", "/preview/set", json.dumps({"scenario": "heating_warm"}), {"Content-Type": "application/json"})
        self.assertEqual(json.loads(s.request("GET", "/api/profile_exec")[2])["warm"], {"c": 337.8, "e": 2, "r": [[4, 72]]})
        s.request("POST", "/preview/set", json.dumps({"scenario": "heating"}), {"Content-Type": "application/json"})
        self.assertNotIn("warm", json.loads(s.request("GET", "/api/profile_exec")[2]))

    def test_deferred_creep_scenario_reports_the_plain_reason(self):
        s = self.s
        s.request("POST", "/preview/set", json.dumps({"scenario": "deferred_creep"}), {"Content-Type": "application/json"})
        d = json.loads(s.request("GET", "/api/profile_exec")[2])
        w = d["weak_release"]
        self.assertTrue(w["deferred"] and w["deferred_wait"] and w["deferred_about"])
        self.assertEqual(w["deferred_why"], "creep")
        self.assertTrue(d["remaining_is_estimate"])

    def test_deferred_dip_scenario_reports_the_plain_reason(self):
        s = self.s
        s.request("POST", "/preview/set", json.dumps({"scenario": "deferred_dip"}), {"Content-Type": "application/json"})
        w = json.loads(s.request("GET", "/api/profile_exec")[2])["weak_release"]
        self.assertTrue(w["deferred"] and w["deferred_wait"] and w["deferred_dip"])
        self.assertNotIn("deferred_why", w)

    def test_scenarios_load_and_have_the_documented_keys(self):
        names = [x["name"] for x in serve.list_scenarios()]
        self.assertEqual(len(names), 42)
        for n in names:
            with open(os.path.join(PREVIEW, "scenarios", n + ".json"), encoding="utf-8") as fh:
                d = json.load(fh)
            for k in ("format", "name", "title", "setup_complete", "zones", "zone_names", "thermocouple_lost", "safety_link", "trip", "run", "temps", "cooling",
                      "autotune", "update", "web"):
                self.assertIn(k, d, n)
            self.assertEqual(len(d["thermocouple_lost"]), d["zones"], n)
            self.assertGreaterEqual(len(d["temps"]), d["zones"], n)
            st, _, body = self.s.request("POST", "/preview/set", json.dumps({"scenario": n}), {"Content-Type": "application/json"})
            self.assertEqual(st, 200, n)
            for p in ("/api/status", "/api/profile_exec", "/api/readiness", "/api/autotune"):
                self.assertEqual(self.s.request("GET", p)[0], 200, (n, p))


if __name__ == "__main__":
    unittest.main()
