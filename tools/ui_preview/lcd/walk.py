"""Presses through the LCD pages like a user and saves one PNG per page. Usage: walk.py <scenario_dir> <outdir> [scenario ...]
Coordinates are for the 480x320 landscape panel. Used by test_lcd.py and for the visual review."""
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lcdshot import Lcd

DIGIT_1 = (108, 75); OK = (372, 238); CANCEL = (240, 292)
GEAR = (455, 20)
BACK = {"diagnostics": (333, 20), "profiles": (293, 20), "segments": (335, 20)}
HUB = {"profiles": (82, 80), "temperature": (234, 80), "network": (386, 80), "safety": (82, 156), "diagnostics": (234, 156), "units": (386, 156)}


class Walker:
    def __init__(self, scenario):
        self.lcd = Lcd(scenario)
        self.shots = []

    def tap(self, x, y, settle=1200):
        self.lcd.send("press %d %d" % (x, y)); self.lcd.send("release")
        self.lcd.send("advance %d" % settle)

    def shot(self, path):
        self.lcd.shot(path); self.shots.append(path)

    def pin(self):
        for _ in range(4): self.tap(*DIGIT_1)
        self.tap(*OK, settle=1500)

    def open_hub(self):
        self.tap(*GEAR)
        self.pin()

    def close(self): self.lcd.close()


def run(scn_dir, outdir, names):
    os.makedirs(outdir, exist_ok=True)
    for name in names:
        w = Walker(os.path.join(scn_dir, name + ".json"))
        o = lambda s: os.path.join(outdir, "%s_%s.png" % (name, s))
        w.shot(o("home"))
        w.open_hub(); w.shot(o("hub"))
        for page in ("temperature", "safety", "diagnostics", "network", "profiles"):
            w.tap(*HUB[page]); w.shot(o(page))
            w.tap(*BACK.get(page, (413, 20)))
        w.close()


if __name__ == "__main__":
    run(sys.argv[1], sys.argv[2], sys.argv[3:])
