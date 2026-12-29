#!/usr/bin/env python3
"""Shows on a PC what the receiver shows on its display: video, flight controller OSD and menu. Works without a display on the board too.

    python3 preview.py [ADDRESS]        ADDRESS: 10.55.0.1 (the USB cable) if left out

Needs mpv 0.38 or newer and Python 3.8 or newer, Linux or macOS. Keys in the window:
arrows and Enter: menu, Backspace: back, F9: record on the board, f: full screen, q: close."""
# only Python's own library, so that it runs without an installation
import json, math, os, select, shutil, signal, socket, struct, subprocess, sys, tempfile, threading, time

# letters as in view/uinet.h
KEYS = {"UP": "u", "DOWN": "d", "LEFT": "l", "RIGHT": "r", "ENTER": "o", "KP_ENTER": "o", "BS": "b", "F9": "R"}
# the same limit as in Main.java: a broken header must not reserve gigabytes
MAX = 4096 * 2304


def unpack(data):
    # run lengths: the menu is mostly empty, so this shrinks it a lot and costs the board almost nothing
    """pairs (count, pixel) -> pixels"""
    v = memoryview(data).cast("I")
    return b"".join([p.to_bytes(4, sys.byteorder) * n for n, p in zip(v[::2], v[1::2])])


class Mpv:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX)
        # 15 s [G] for mpv to open its socket
        end = time.time() + 15
        while True:
            try:
                self.s.connect(path)
                break
            except OSError:
                if time.time() > end:
                    raise
                time.sleep(0.05)
        self.buf = b""

    def do(self, *c):
        self.s.sendall(json.dumps({"command": c}).encode() + b"\n")

    def events(self):
        d = self.s.recv(65536)
        if not d:
            raise EOFError
        *lines, self.buf = (self.buf + d).split(b"\n")
        return [json.loads(x) for x in lines if x]


class Fields:
    """Analog mode: the board sends single fields as bare pictures, each only when we ask for it, so that none pile up on the way. They go to mpv through a pipe."""
    def __init__(self, host, fifo):
        self.host, self.fifo, self.sent, self.ms = host, fifo, 0, 0.0

    # the board says in the header what it sends: the same address gives H.265 in Avatar mode
    def start(self):
        """None: Avatar mode (H.265). Otherwise the options for mpv"""
        s = socket.create_connection((self.host, 8080), 2)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        s.settimeout(5)
        s.sendall(b"GET /live.h265 HTTP/1.0\r\n\r\n")
        f = s.makefile("rb")
        kind = b""
        while (x := f.readline().strip()):
            if x.lower().startswith(b"content-type:"):
                kind = x
        if b"yuv4mpeg" not in kind:
            s.close()
            return None
        h = int(next(x[1:] for x in f.readline().split() if x[:1] == b"H"))
        threading.Thread(target=self.pump, args=(s, f, 720 * h * 3 // 2, self.clock()), daemon=True).start()
        # 60 is not 59.94: mpv shows each picture at once anyway ("--untimed")
        return {"demuxer": "rawvideo", "demuxer-rawvideo-w": "720", "demuxer-rawvideo-h": str(h), "demuxer-rawvideo-fps": "60" if h == 240 else "50", "demuxer-rawvideo-mp-format": "yuv420p", "video-aspect-override": "4:3"}

    def clock(self):
        """the board's clock minus ours, in us"""
        s = socket.create_connection((self.host, 8080), 2)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        s.sendall(b"GET /clock HTTP/1.0\r\n\r\n")
        f, best = s.makefile("rb"), (1e9, 0)
        # the shortest of 20 round trips is the one nothing disturbed; half of it is taken as the way there
        while f.readline().strip():
            pass
        for _ in range(20):
            a = time.monotonic() * 1e6
            s.sendall(b"x")
            t = int(f.readline())
            b = time.monotonic() * 1e6
            best = min(best, (b - a, t - (a + b) / 2))
        s.close()
        return best[1]

    def pump(self, s, f, size, off):
        try:
            with s, open(self.fifo, "wb", buffering=0) as out:
                while True:
                    head = f.readline()
                    d = f.read(size)
                    if len(d) < size:
                        return
                    v = memoryview(d)
                    while v:
                        v = v[out.write(v):]
                    # "got it": the board never has more than two on the way (analog/ana.cpp)
                    s.sendall(b"1")
                    self.sent += 1
                    # running average over about 20 pictures; the board's birth time brought to our clock
                    self.ms += (time.monotonic() * 1e6 + off - int(head.split(b"XT=")[1]) - self.ms * 1e3) / 1e3 * .05
        except (OSError, ValueError, IndexError):
            pass

# 8081 is not HTTP on purpose, see view/uinet.h

class Board:
    """the connection to port 8081; connects again by itself"""
    def __init__(self, host):
        self.host, self.s, self.buf, self.next, self.told = host, None, bytearray(), 0, False

    def connect(self):
        if self.s or time.time() < self.next:
            return
        # 2 s between tries
        self.next = time.time() + 2
        try:
            self.s = socket.create_connection((self.host, 8081), 1)
            self.s.sendall(b"AVUI1\n")
            self.s.settimeout(5)
            self.buf.clear()
            self.told = False
        except OSError as e:
            self.close()
            if not self.told:
                print(f"No menu from {self.host} yet ({e}). It needs receiver 0.5.0 or newer. Still trying.")
                self.told = True

    def close(self):
        if self.s:
            self.s.close()
        self.s = None

    def key(self, k):
        try:
            if self.s:
                self.s.sendall(k.encode())
        except OSError:
            self.close()

    def newest(self):
        """reads what is there; the newest complete layer or None"""
        try:
            d = self.s.recv(1 << 20)
        except OSError:
            d = b""
        if not d:
            self.close()
            return None
        self.buf += d
        got = None
        while len(self.buf) >= 24:
            magic, w, h, scale, aspect, n = struct.unpack_from("=4s5I", self.buf)
            # the layer has to fit a screen and 8 bytes per pair; anything else is not our board
            if magic != b"AVUI" or not 0 < w * h <= MAX or n > 8 * MAX or n % 8:
                self.close()
                return None
            if len(self.buf) < 24 + n:
                break
            got = w, h, scale, aspect, bytes(self.buf[24:24 + n])
            del self.buf[:24 + n]
        return got


def main():
    if len(sys.argv) > 2 or sys.argv[1:2] in (["-h"], ["--help"]):
        sys.exit(__doc__)
    host = sys.argv[1] if len(sys.argv) > 1 else "10.55.0.1"
    if not shutil.which("mpv"):
        sys.exit("mpv is missing. Install it with your package manager.")
    url = f"http://{host}:8080/live.ts"
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))      # closes mpv too
    # /dev/shm: the layer goes to mpv as a file each time it changes; no reason to wear out a disk
    with tempfile.TemporaryDirectory(dir="/dev/shm" if os.path.isdir("/dev/shm") else None) as tmp:
        ipc = os.path.join(tmp, "s")
        # every option that makes mpv keep fewer pictures. [M] 17 to 45 ms from the radio to the player, analog
        p = subprocess.Popen(["mpv", "--no-config", "--profile=low-latency", "--untimed", "--no-cache", "--demuxer-readahead-secs=0", "--demuxer-thread=no", "--video-latency-hacks=yes", "--swapchain-depth=1", "--video-sync=desync", "--idle=yes", "--force-window=immediate", "--geometry=1280x720", "--no-keepaspect-window",
                              "--no-osc", "--osd-level=0", "--title=AVATAR-SBC-VRX", "--no-audio", "--hwdec=auto-safe", "--msg-level=all=fatal", "--ytdl=no", f"--input-ipc-server={ipc}", *os.environ.get("MPV_ARGS", "").split()])
        try:
            run(Mpv(ipc), Board(host), url, tmp)
        except (EOFError, BrokenPipeError, ConnectionResetError, KeyboardInterrupt):
            pass
        finally:
            p.terminate()
            p.wait()


def run(mpv, board, url, tmp):
    for k, c in KEYS.items():
        mpv.do("keybind", k, f"script-message board {c}")
    layer, win, n, retry, ask = None, (0, 0), 0, 0.0, 0.0
    fifo = f"{tmp}/v"
    os.mkfifo(fifo)
    fields, shown = Fields(board.host, fifo), time.time()
    while True:
        board.connect()
        if retry and time.time() > retry:
            retry = 0.0
            try:
                opt = fields.start()
                mpv.do("loadfile", fifo if opt else url, "replace", -1, opt or {})
            except (OSError, ValueError, StopIteration):
                retry = time.time() + 1
        if os.environ.get("DELAY") and time.time() - shown > 1:
            shown = time.time()
            print(f"{fields.sent} fields, {fields.ms:.1f} ms from the radio until mpv has it", flush=True)
        if time.time() > ask:   # asked for, not observed: mpv does not announce every change
            ask = time.time() + 0.25
            mpv.do("get_property", "osd-dimensions")
        r = select.select([mpv.s] + ([board.s] if board.s else []), [], [], 0.25)[0]
        draw = False
        if mpv.s in r:
            for e in mpv.events():
                if e.get("event") == "client-message" and e.get("args", [])[:1] == ["board"]:
                    board.key(e["args"][1])
                elif isinstance(e.get("data"), dict) and "w" in e["data"]:
                    now = e["data"]["w"], e["data"]["h"]
                    win, draw = now, draw or now != win
                elif e.get("event") in ("end-file", "idle"):   # no video yet, or the board started again
                    retry = time.time() + 1
        if board.s in r:
            new = board.newest()
            if new:
                w, h, scale, aspect, data = new
                px = unpack(data)
                if len(px) == w * h * 4:
                    # the board can show the picture smaller or in 4:3; the layer is drawn for that, so the video has to follow
                    if not layer or layer[2:] != (scale, aspect):   # the video as large as on the board's display
                        mpv.do("set_property", "video-zoom", math.log2(max(scale, 1) / 100))
                        # 960 x 720 from 160 on: the middle of 1280, as view.c cuts it
                        mpv.do("set_property", "video-crop", "960x720+160+0" if aspect else "")
                    layer, draw, n = (w, h, scale, aspect), True, n ^ 1
                    with open(f"{tmp}/{n}", "wb") as f:
                        f.write(px)
            elif not board.s:
                layer = None
                mpv.do("overlay-remove", 0)
        if draw and layer and min(win) > 0:
            w, h = layer[:2]
            z = min(win[0] / w, win[1] / h)
            dw, dh = max(1, round(w * z)), max(1, round(h * z))
            mpv.do("overlay-add", 0, (win[0] - dw) // 2, (win[1] - dh) // 2, f"{tmp}/{n}", 0, "bgra", w, h, w * 4, dw, dh)


if __name__ == "__main__":
    main()
