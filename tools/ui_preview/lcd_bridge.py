"""Bridge to the LCD preview program (tools/ui_preview/lcd). This is the only file that starts a process, and the
only program it starts is the local LCD preview executable found below. Text lines go in over stdin and frames come
back over stdout; nothing here touches a network or a serial port.
"""
import os
import struct
import subprocess
import threading
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
LCD_W, LCD_H = 480, 320
CANDIDATES = [os.path.join(HERE, "lcd", "build", "lcd_preview.exe")]


def find_exe():
    for c in CANDIDATES:
        if os.path.isfile(c):
            return c
    return None


def rgb565_to_png(buf, w=LCD_W, h=LCD_H):
    rows = []
    for y in range(h):
        row = bytearray([0])
        base = y * w * 2
        for x in range(w):
            v = buf[base + 2 * x] | (buf[base + 2 * x + 1] << 8)
            row += bytes(((v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31))
        rows.append(bytes(row))
    raw = zlib.compress(b"".join(rows), 6)

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", raw) + chunk(b"IEND", b"")


class LcdBridge:
    def __init__(self):
        self.exe = find_exe()
        self.proc = None
        self.lock = threading.Lock()

    def reason(self):
        """Plain sentence for the start page when there is no LCD picture."""
        if self.exe:
            return ""
        why = os.path.join(HERE, "lcd", "build", "why_not.txt")
        try:
            with open(why, encoding="ascii", errors="replace") as f:
                return f.read().strip()
        except OSError:
            return "The LCD picture is not shown because the LCD program has not been built yet (start_preview.cmd builds it the first time)."

    @property
    def available(self):
        return self.exe is not None

    def _ensure(self):
        if self.proc is not None and self.proc.poll() is None:
            return True
        if not self.exe:
            return False
        self.proc = subprocess.Popen([self.exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, cwd=os.path.dirname(self.exe))
        return True

    def command(self, line):
        with self.lock:
            if not self._ensure():
                return False
            try:
                self.proc.stdin.write((line + "\n").encode())
                self.proc.stdin.flush()
            except OSError:
                self.proc = None
                return False
            return True

    def frame_png(self):
        with self.lock:
            if not self._ensure():
                return None
            try:
                self.proc.stdin.write(b"frame\n")
                self.proc.stdin.flush()
                head = self.proc.stdout.readline().decode("ascii", "replace").split()
                if len(head) != 4 or head[0] != "FRAME":
                    return None
                w, h, n = int(head[1]), int(head[2]), int(head[3])
                buf = b""
                while len(buf) < n:
                    part = self.proc.stdout.read(n - len(buf))
                    if not part:
                        return None
                    buf += part
                return rgb565_to_png(buf, w, h)
            except (OSError, ValueError):
                self.proc = None
                return None

    def close(self):
        with self.lock:
            if self.proc is not None and self.proc.poll() is None:
                try:
                    self.proc.stdin.write(b"quit\n")
                    self.proc.stdin.flush()
                    self.proc.wait(timeout=3)
                except (OSError, subprocess.TimeoutExpired):
                    self.proc.kill()
                for pipe in (self.proc.stdin, self.proc.stdout):
                    try:
                        pipe.close()
                    except OSError:
                        pass
            self.proc = None
