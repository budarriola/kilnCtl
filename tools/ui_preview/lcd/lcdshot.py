"""Test driver: runs lcd_preview.exe, sends commands, writes PNGs. Usage: lcdshot.py <scenario.json> <out.png> [cmd ...]
Commands like "press 100 200", "release", "unit F", "speed 60", "wait 500" (ms) and "shot name" (extra PNG)."""
import os, struct, subprocess, sys, time, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
EXE = os.path.join(HERE, "build", "lcd_preview.exe")


def png(buf, w, h):
    rows = []
    for y in range(h):
        row = bytearray([0])
        for x in range(w):
            v = buf[(y * w + x) * 2] | (buf[(y * w + x) * 2 + 1] << 8)
            row += bytes(((v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31))
        rows.append(bytes(row))
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(b"".join(rows), 6)) + chunk(b"IEND", b"")


class Lcd:
    def __init__(self, scenario=None):
        self.p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=(None if os.environ.get("PREVIEW_TIMING") else subprocess.DEVNULL), cwd=os.path.dirname(EXE))
        if scenario:
            self.send("scenario " + scenario)

    def send(self, line):
        self.p.stdin.write((line + "\n").encode()); self.p.stdin.flush()

    def frame(self):
        t0 = time.time()
        self.send("frame")
        hdr = self.p.stdout.readline().decode().split()
        assert hdr[0] == "FRAME", hdr
        w, h, n = int(hdr[1]), int(hdr[2]), int(hdr[3])
        self.w, self.h = w, h
        data = b""
        while len(data) < n:
            chunk = self.p.stdout.read(n - len(data))
            if not chunk: raise EOFError
            data += chunk
        self.last_ms = (time.time() - t0) * 1000
        return data

    def shot(self, path):
        d = self.frame(); open(path, "wb").write(png(d, self.w, self.h))

    def close(self):
        try:
            self.send("quit")
        except OSError:
            pass
        try:
            self.p.wait(timeout=5)
        except Exception:
            self.p.kill()


if __name__ == "__main__":
    lcd = Lcd(sys.argv[1])
    out = sys.argv[2]
    for c in sys.argv[3:]:
        if c.startswith("wait "): time.sleep(int(c[5:]) / 1000)
        elif c.startswith("shot "): lcd.shot(c[5:])
        else: lcd.send(c)
    lcd.shot(out)
    print("frame ms", round(lcd.last_ms))
    lcd.close()
