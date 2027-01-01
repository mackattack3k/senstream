#!/usr/bin/env python3
"""Runs build/pkg/Senstream.exe, the very file for the unit, in an ARM emulator, with real clips on a made-up USB stick.

  .venv/bin/python tests/emulate.py <film|plain|silent|taken|handover|broken|leave|dry|backing|covered|own|own_slow|server|own_server|tls|display>     one of the stories below; tests/run.py runs them all
  own, own_slow and own_server: a unit without libomxr_core.dll, as an IHU 3.0 is
  server, own_server, tls and display need JELLY, JELLY_USER and JELLY_PASSWORD in the environment: a Jellyfin made for testing, see README
  on the processor of an IHU 3.2; with CPU=A9 in the environment on that of a 3.0
  needs: pip install unicorn pillow; ffmpeg

From Android Auto+ (aaayd), tests/emulate.py. Windows CE, Qt, OpenGL ES, the decoder and the car are stand-ins written from what was read
out of the unit's files. So this shows that the program does what it should with them, not that the unit behaves like them. Time is made
up: work takes none, so nothing here says whether the unit is fast enough."""
import array
import collections
import http.server
import io
import importlib.util
import os
import json
import re
import select
import shutil
import socket
import ssl
import struct
import subprocess
import sys
import threading
import time
import urllib.request
import zlib

from PIL import Image
from unicorn import Uc, UcError, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_THUMB
from unicorn.arm_const import *

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STORY = sys.argv[1] if len(sys.argv) > 1 else "film"
PKG = os.path.join(HERE, "build", "pkg")
CPU = os.environ.get("CPU", "A15")
OUT = os.path.join(HERE, "build", "emulate", CPU + "-" + STORY)
UNIT = os.path.join(OUT, "unit")
APP = "\\HDD3\\Qt\\0x000000e8\\app\\"
DATA = os.path.join(UNIT, "HDD3", "Qt", "0x000000e8", "data")
STICK = os.path.join(UNIT, "UH1", "Senstream")
STUBS, HEAP, HEAP_SIZE, STACKS, STACK, BACK = 0x70000000, 0x20000000, 0x08000000, 0x60000000, 0x100000, 0x700FFF00
R = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3]
NEVER = float("inf")
SECONDS = 8

shutil.rmtree(OUT, ignore_errors=True)
os.makedirs(DATA)
shutil.copytree(PKG, os.path.join(UNIT, "HDD3", "Qt", "0x000000e8", "app"))
spec = importlib.util.spec_from_file_location("make_clip", os.path.join(HERE, "tools", "make-clip.py"))
make_clip = importlib.util.module_from_spec(spec); spec.loader.exec_module(make_clip)


def clip(name, kind):
    """noise for sound: any few samples of it tell where in the clip they are"""
    os.makedirs(STICK, exist_ok=True)
    make_clip.run(["-f", "lavfi", "-i", "testsrc2=s=736x416:r=25:d=%d" % SECONDS, "-f", "lavfi", "-i", "anoisesrc=r=48000:a=0.3:seed=5:d=%d" % SECONDS]
                  + make_clip.video(kind) + make_clip.SOUND, os.path.join(STICK, name))
    ask = lambda s: [int(l.strip(",")) // 2 // 45 for l in subprocess.check_output(["ffprobe", "-v", "error", "-select_streams", s, "-show_entries", "packet=pts", "-of", "csv=p=0", os.path.join(STICK, name)], text=True).split()]
    pcm = array.array("h", subprocess.check_output(["ffmpeg", "-v", "error", "-flags2", "+skip_manual", "-i", os.path.join(STICK, name), "-map", "0:a:0", "-f", "s16le", "-"]))
    return sorted(ask("v:0")), ask("a:0")[0], pcm


uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
uc.ctl_set_cpu_model({"A9": UC_CPU_ARM_CORTEX_A9, "A15": UC_CPU_ARM_CORTEX_A15}[CPU])
uc.reg_write(UC_ARM_REG_C1_C0_2, uc.reg_read(UC_ARM_REG_C1_C0_2) | (0xF << 20))
uc.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
u32 = lambda a: struct.unpack("<I", uc.mem_read(a, 4))[0]
i32 = lambda a: struct.unpack("<i", uc.mem_read(a, 4))[0]
s32 = lambda v: v - (1 << 32) if v >> 31 else v
w32 = lambda a, *v: uc.mem_write(a, struct.pack("<%dI" % len(v), *[x & 0xFFFFFFFF for x in v]))


def cstr(a):
    b = b""
    while b"\0" not in b: b += bytes(uc.mem_read(a + len(b), 16))
    return b[:b.index(b"\0")].decode("latin-1")


def wstr(a, n=None):
    out = ""
    while n is None or len(out) < n:
        c = struct.unpack("<H", uc.mem_read(a + 2 * len(out), 2))[0]
        if n is None and not c: break
        out += chr(c)
    return out


wput = lambda a, t: uc.mem_write(a, t.encode("utf-16le") + b"\0\0")

# ---- memory ----
uc.mem_map(HEAP, HEAP_SIZE)
uc.mem_map(STUBS, 0x100000)
uc.mem_map(STACKS, 96 * STACK)
heap_at, sizes, spare = HEAP, {}, {}


def alloc(n):
    global heap_at
    n = max(8, (n + 7) & ~7)
    if spare.get(n):
        a = spare[n].pop(); uc.mem_write(a, b"\0" * n)
    else:
        a, heap_at = heap_at, heap_at + n + 16
        assert heap_at < HEAP + HEAP_SIZE, "out of memory"
        uc.mem_write(a + n, b"\xA5" * 16)                # a fence behind each block
    sizes[a] = n
    return a


def fences():
    return [hex(a) for a, n in sizes.items() if bytes(uc.mem_read(a + n, 16)) != b"\xA5" * 16]


# ---- the program ----
exe = open(os.path.join(PKG, "Senstream.exe"), "rb").read()
pe = struct.unpack_from("<I", exe, 0x3C)[0]
opt = pe + 24
entry, base = struct.unpack_from("<I", exe, opt + 16)[0], struct.unpack_from("<I", exe, opt + 28)[0]
size = (struct.unpack_from("<I", exe, opt + 56)[0] + 0xFFF) & ~0xFFF
uc.mem_map(base, size)
for i in range(struct.unpack_from("<H", exe, pe + 6)[0]):
    vs, va, rs, ro = struct.unpack_from("<4I", exe, opt + struct.unpack_from("<H", exe, pe + 20)[0] + 40 * i + 8)
    uc.mem_write(base + va, exe[ro:ro + min(rs, vs)])
names, by_name = [], {}


def stub(name):
    if name not in by_name:
        by_name[name] = STUBS + 4 * len(names)
        uc.mem_write(by_name[name], b"\x70\x47\x00\xbf")      # bx lr
        names.append(name)
    return by_name[name] | 1


o = base + struct.unpack_from("<I", exe, opt + 104)[0]
while u32(o + 12):
    ilt, iat, k = base + (u32(o) or u32(o + 16)), base + u32(o + 16), 0
    while u32(ilt + 4 * k):
        n = cstr(base + u32(ilt + 4 * k) + 2)
        w32(iat + 4 * k, alloc(32) if n.startswith("?staticMetaObject") else stub(n))
        k += 1
    o += 20

# ---- threads: one runs until it waits ----
now, stop = 1000.0, None
threads, current, stacks = [], None, list(range(96))


class Thread:
    def __init__(self, fn, args, name, reserved=0):
        self.name, self.wake, self.on, self.then, self.reserved = name, now, None, None, reserved or 0x100000
        self.place = stacks.pop(0)
        self.low = STACKS + STACK * self.place
        self.top = self.low + STACK - 64
        uc.mem_write(self.low, b"\xCD" * (STACK - 64))
        for r in R: uc.reg_write(r, 0)
        for r, a in zip(R, args): uc.reg_write(r, a & 0xFFFFFFFF)
        sp = self.top
        for i, a in enumerate(args[4:]): w32(sp + 4 * i, a)
        uc.reg_write(UC_ARM_REG_SP, sp)
        uc.reg_write(UC_ARM_REG_LR, BACK | 1)
        uc.reg_write(UC_ARM_REG_PC, fn)
        self.ctx, self.pc = uc.context_save(), fn

    def used(self):
        b = bytes(uc.mem_read(self.low, STACK - 64))
        return len(b) - (len(b) - len(b.lstrip(b"\xCD")))


def run(t, result=None):
    global current, stop
    current, stop = t, None
    uc.context_restore(t.ctx)
    if result is not None: uc.reg_write(R[0], result & 0xFFFFFFFF)
    try: uc.emu_start(t.pc, BACK)
    except UcError as e:
        print("CRASH in", t.name, e, "pc %x lr %x sp %x" % tuple(uc.reg_read(r) for r in (UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP)))
        raise
    if stop is None:
        t.wake = NEVER
        if t in threads: threads.remove(t); stacks.append(t.place)
        return "ended"
    t.pc = uc.reg_read(UC_ARM_REG_LR)
    t.ctx = uc.context_save()
    return stop


def pause(why, until, on=None, then=None):
    """on: a condition that ends the wait early; then: called at its end, gives what the function returns"""
    global stop
    assert not in_call, "the GUI thread waits in " + why
    stop = why
    current.wake, current.on, current.then = until, on, then
    uc.emu_stop()


in_call = 0


def call(fn, *args):
    """calls a function of the program on the GUI thread, which waits in exec()"""
    global in_call, current
    before, current = current, gui
    uc.context_restore(gui.ctx)
    for r, v in zip(R, args): uc.reg_write(r, v & 0xFFFFFFFF)
    uc.reg_write(UC_ARM_REG_LR, BACK | 1)
    in_call = 1
    uc.emu_start(fn, BACK)
    in_call = 0; current = before
    return uc.reg_read(R[0])


# ---- the stand-ins ----
files, events, next_handle, locks, last_error = {}, {}, 100, {}, 0
props, links, timers, full_asked, updates, tiles, next_frame = {}, {}, {}, [], 0, [], 0
layout = (0, 0, 0, 0, 0, 0, 0)
born, pending, wave_done, mutexes, missing = [], [], [], {}, {"libomxr_core.dll"} if STORY.startswith("own") else set()


Told = collections.namedtuple("Told", "at lines name size picture")      # what the driver display was told


class Car: sound_free, listener, hu, log, opened, writes, end, told, display = True, 0, 0, [], 0, [], 0, 0, []
Car.mode, Car.asked_mode, shared, maps = 1, 0, {}, {}                      # the display's mode; the unit's named memories
Car.memory = NEVER                                     # the largest piece that the unit gives
class Gl: calls, bound, unit, blend, tex, shown, shapes, mix, first, size, quads, base, textures = {}, {}, 0, False, {}, [], 0, None, None, None, [], 0, 10


class Own:
    """the app's own decoder really runs here. Its pictures tell no time: they are compared with those that ffmpeg makes of the clip, bit for bit"""
    made = None

    @classmethod
    def learn(cls, clip, times):
        raw = subprocess.check_output(["ffmpeg", "-v", "error", "-i", clip, "-map", "0:v", "-fps_mode", "passthrough", "-f", "rawvideo", "-pix_fmt", "nv12", "-"])
        n = 736 * 416 * 3 // 2; assert len(raw) == n * len(times)
        cls.made = {zlib.crc32(raw[n * i:n * i + n]): ms for i, ms in enumerate(times)}; assert len(cls.made) == len(times)

    @classmethod
    def which(cls, y, uv, w, h):
        k = zlib.crc32(bytes(uc.mem_read(uv, w * h // 2)), zlib.crc32(bytes(uc.mem_read(y, w * h))))
        return k if cls.made is None else cls.made.get(k, -1 - k)      # below 0: a picture that ffmpeg does not make


class Decoder:
    comp, cb, state, ports, buffers, inputs, free_out, log, broken, held, slow = 0, 0, 1, {}, {0: [], 1: []}, [], [], [], 0, [], 0


def real(path): return os.path.join(UNIT, *[p for p in path.split("\\") if p])
def arg(i): return uc.reg_read(R[i]) if i < 4 else u32(uc.reg_read(UC_ARM_REG_SP) + 4 * (i - 4))


def handle(v):
    global next_handle
    next_handle += 4
    files[next_handle] = v
    return next_handle


def variant(a):
    kind, v = u32(a), u32(a + 4)
    return s32(v) if kind == 1 else wstr(u32(v))


def later(fn, *args): pending.append((fn, args))           # on a thread of its own, made when nothing else runs


def find_data(a, path, name):
    st = os.stat(os.path.join(path, name))
    d = os.path.isdir(os.path.join(path, name))
    uc.mem_write(a, b"\0" * 560)
    w32(a, 0x10 if d else 0x80); w32(a + 28, 0, st.st_size)
    wput(a + FIND_NAME, name)


FIND_NAME = 40                                         # Windows CE has dwOID in front of the name


class Net: socks, permits, engine, calls, cb, error, https, cut, waits = {}, set(), 0, [], 0, 0, 0, False, False
Net.film, Net.left = None, NEVER                       # the connection that a film or a song comes over, and how many bytes of it may still come


def net_ready(s, write):
    """real time passes here, while the unit's stands: the server is a real one"""
    if s not in Net.socks: return True
    if Net.cut or (s == Net.film and Net.left < 1 and not write): return False
    if write: return True
    Net.waits = True
    return bool(select.select([Net.socks[s]], [], [], .001)[0])


# ---- what is on the screen: the letters themselves, by their places in the font's picture ----
font = open(os.path.join(HERE, "content", "font.bin"), "rb").read()
FW, FH, FN = struct.unpack_from("<3H", font, 4)
letter_at = {(g[2], g[3]): (chr(g[0]), g[1]) for g in (struct.unpack_from("<6H2hH", font, 12 + 18 * i) for i in range(FN)) if g[4]}


def letters():
    out, b = [], b"".join(Gl.quads)
    for i in range(0, len(b) - 263, 44):
        v = struct.unpack_from("<4f4B4f2f", b, i)
        if v[11] != 1: continue
        g = letter_at.get((round(v[12] * FW), round(v[13] * FH)))
        if g and v[7] > 100: e = struct.unpack_from("<2f", b, i + 5 * 44); out.append((g[0], g[1], (v[0] + e[0]) / 2, (v[1] + e[1]) / 2))
    return out[::1]


def screen(): return "".join(c for c, *_ in letters())
def sees(s): return s.replace(" ", "") in screen()
def where(s, last=False):
    l, s = letters(), s.replace(" ", ""); t = "".join(c for c, *_ in l); i = t.rfind(s) if last else t.find(s)
    if i < 0: raise SystemExit("FAIL  %r is not on the screen: %s" % (s, t[:600]))
    part = l[i:i + len(s)]; return sum(x[2] for x in part) / len(part), sum(x[3] for x in part) / len(part)


def omx_state(new):
    Decoder.state = new
    Decoder.log.append(("state", new))
    later(u32(Decoder.cb), Decoder.comp, 0, 0, 0, new, 0)


def decode():
    """a whole picture goes in; pictures come out in the order of their times, two later, as with B-pictures"""
    while Decoder.inputs and Decoder.free_out:
        end = next((i for i, d in enumerate(Decoder.inputs) if d[2] & 0x10), None)
        if end is None: return
        done, Decoder.inputs = Decoder.inputs[:end + 1], Decoder.inputs[end + 1:]
        for *_, b in done: later(u32(Decoder.cb + 4), Decoder.comp, 0, b)
        assert done[0][0][:4] == b"\0\0\0\1" or done[0][0][:3] == b"\0\0\1"
        Decoder.held.append(done[0][1] // 1000); Decoder.held.sort()
        if len(Decoder.held) <= 2: continue
        ms, b, p = Decoder.held.pop(0), Decoder.free_out.pop(0), Decoder.ports[1]
        line, lines = p[14], p[15]
        y = bytearray(bytes([ms // 40 & 255]) * (line * lines)); y[:4] = struct.pack("<I", ms)
        for i in range(p[13], lines): y[i * line:(i + 1) * line] = b"\xEE" * line       # below the picture: never to be seen
        uv = bytes((i & 1) * 100 + 50 for i in range(line)) * (lines // 2)
        uc.mem_write(u32(b + 8), bytes(y) + uv); w32(b + 0x10, len(y) + len(uv)); w32(b + 0x40, 0x10)
        w32(b + 0x38, ms * 1000 & 0xFFFFFFFF, ms * 1000 >> 32) if STORY != "plain" else w32(b + 0x38, 0, 0)      # and one that tells no times
        Decoder.log.append(("picture", ms))
        later(u32(Decoder.cb + 8), Decoder.comp, 0, b)


def on_call(_uc, at, _size, _):
    global updates, last_error
    n = names[(at - STUBS) // 4]
    r = 0
    if n == "EnterCriticalSection":
        o = locks.get(arg(0))
        assert o is None or o[0] is current, "%s waits for a lock that %s holds while it sleeps" % (current.name, o[0].name)
        locks[arg(0)] = (current, (o[1] if o else 0) + 1); return
    if n == "LeaveCriticalSection":
        o = locks[arg(0)]; assert o[0] is current
        locks[arg(0)] = (current, o[1] - 1) if o[1] > 1 else None; return
    if n == "GetTickCount": r = int(now)
    elif n == "LocalAlloc": r = alloc(arg(1)) if arg(1) <= Car.memory else 0
    elif n == "LocalFree": spare.setdefault(sizes.pop(arg(0)), []).append(arg(0))
    elif n == "memcpy": uc.mem_write(arg(0), bytes(uc.mem_read(arg(1), arg(2)))); return
    elif n == "Sleep": return pause("Sleep", now + max(1, arg(0)))
    elif n == "CreateEventW": r = handle(None); events[r] = bool(arg(2))
    elif n == "EventModify": events[arg(0)] = arg(1) == 3; r = 1
    elif n == "WaitForSingleObject":
        e, ms = arg(0), arg(1)
        if e in mutexes: assert mutexes[e] is None; mutexes[e] = current; uc.reg_write(R[0], 0); return

        def end():
            if events[e]: events[e] = False; return 0
            return 258
        return pause("Wait", now + ms, lambda: events[e], end)
    elif n == "InitializeCriticalSection": pass
    elif n in ("GetSystemTime", "GetLocalTime"): uc.mem_write(arg(0), struct.pack("<8H", 2026, 12, 6, 26, 9, 5, 7, 0))
    elif n == "CreateMutexW": r = handle("mutex"); mutexes[r] = None
    elif n == "ReleaseMutex": mutexes[arg(0)] = None; r = 1
    elif n == "MoveFileW":
        a, b = real(wstr(arg(0))), real(wstr(arg(1)))
        if os.path.exists(a) and not os.path.exists(b): os.rename(a, b); r = 1
    elif n == "GetLastError": r = last_error
    elif n == "CreateFileMappingW":                      # only what the unit has made may be opened; nothing new may stay
        assert arg(0) == 0xFFFFFFFF and arg(2) == 4
        r = handle(None); maps[r] = shared.get(wstr(arg(5))); last_error = 183 if maps[r] else 0
    elif n == "MapViewOfFile": assert arg(1) == 4, "only for reading"; r = maps[arg(0)]
    elif n == "UnmapViewOfFile": assert arg(0) in shared.values(); r = 1
    elif n.startswith("?GetMonitorMode"): assert current is not gui; r = Car.mode; Car.asked_mode += 1
    elif n == "GetModuleFileNameW": wput(arg(1), APP + "Senstream.exe"); r = len(APP) + 13
    # files
    elif n == "CreateFileW":
        p, w, how = real(wstr(arg(0))), arg(1) & 0x40000000, arg(4)
        try: r = handle(open(p, "rb" if not w else "r+b" if how == 4 and os.path.exists(p) else "w+b"))
        except OSError: r, last_error = 0xFFFFFFFF, 2
    elif n == "ReadFile": d = files[arg(0)].read(arg(2)); uc.mem_write(arg(1), d); w32(arg(3), len(d)); r = 1
    elif n == "WriteFile": files[arg(0)].write(bytes(uc.mem_read(arg(1), arg(2)))); w32(arg(3), arg(2)); r = 1
    elif n == "SetFilePointer": files[arg(0)].seek(s32(arg(1)), arg(3)); r = files[arg(0)].tell()
    elif n == "GetFileSize": files[arg(0)].flush() if files[arg(0)].writable() else 0; r = os.fstat(files[arg(0)].fileno()).st_size
    elif n == "FlushFileBuffers": files[arg(0)].flush(); r = 1
    elif n == "CloseHandle":
        f = files.pop(arg(0), None); r = 1
        if hasattr(f, "close"): f.close()
    elif n == "DeleteFileW":
        try: os.remove(real(wstr(arg(0)))); r = 1
        except OSError: pass
    elif n == "CreateDirectoryW":
        try: os.mkdir(real(wstr(arg(0)))); r = 1
        except OSError: pass
    elif n == "GetFileAttributesW": p = real(wstr(arg(0))); r = 0xFFFFFFFF if not os.path.exists(p) else 0x10 if os.path.isdir(p) else 0x80
    elif n == "FindFirstFileW":
        d, _, pat = wstr(arg(0)).rpartition("\\")
        d, (a, _, z) = real(d), pat.lower().partition("*")
        got = sorted((f for f in os.listdir(d) if f.lower().startswith(a) and f.lower().endswith(z)), reverse=True) if os.path.isdir(d) else []      # a stick has no order
        if not got: r = 0xFFFFFFFF
        else: find_data(arg(1), d, got[0]); r = handle([d, got[1:]])
    elif n == "FindNextFileW":
        d, rest = files[arg(0)]
        if rest: find_data(arg(1), d, rest.pop(0)); r = 1
    elif n == "FindClose": files.pop(arg(0)); r = 1
    elif n == "wsprintfW":
        f, k, out, i = wstr(arg(1)), 2, "", 0
        while i < len(f):
            if f[i] != "%": out += f[i]; i += 1; continue
            j = i + 1
            while f[j] in "0123456789": j += 1
            out += wstr(arg(k)) if f[j] == "s" else ("%" + f[i + 1:j + 1]) % arg(k); k += 1; i = j + 1
        wput(arg(0), out); r = len(out)
    elif n == "CreateThread": born.append((arg(2), arg(3), arg(1))); w32(arg(5), 0x500 + len(all_threads) + len(born)); r = handle(None)
    elif n == "GlobalMemoryStatus": w32(arg(0), 32, 40, 512 << 20, 300 << 20, 0, 0, 1024 << 20, 900 << 20)
    elif n == "CeGenRandom": uc.mem_write(arg(1), os.urandom(arg(0))); r = 1
    # the firewall, and the network: real sockets, but only to where the program has asked leave for
    elif n == "FwpmEngineOpen0": w32(arg(4), 0x99)
    elif n == "FwpmSubLayerAdd0": pass
    elif n == "FwpmFilterAdd0":
        c = u32(arg(1) + 84); assert u32(arg(1) + 80) == 2 and u32(arg(1) + 24) & 8
        Net.permits.add((u32(c + 24), u32(c + 28 + 24)))
    elif n == "WSAStartup": pass
    elif n == "WSAGetLastError": r = Net.error
    elif n == "gethostbyname":
        name = cstr(arg(0)); Net.calls.append(("name", name)); assert (17, 53) in Net.permits
        if name == "jelly.test" and not Net.cut: a = alloc(40); w32(a, 0, 0, 2 | 4 << 16, a + 16, a + 24, 0, 0x0100007F); r = a
        else: Net.error = 11001
    elif n == "socket": r = 0x700 + 4 * len(Net.calls); Net.calls.append(("socket",)); Net.socks[r] = socket.socket()
    elif n == "ioctlsocket": pass
    elif n == "connect":
        port = int.from_bytes(bytes(uc.mem_read(arg(1) + 2, 2)), "big"); Net.calls.append(("connect", port)); r = 0xFFFFFFFF
        if (6, port) not in Net.permits: Net.error = 10013
        else:
            try: Net.socks[arg(0)].connect(("127.0.0.1", Net.https if port == 443 else port)); Net.error = 10035
            except OSError: Net.error = 10061
    elif n == "select":
        rd, wr, bad, tv = arg(1), arg(2), arg(3), arg(4); a = rd or wr; s = u32(a + 4); ms = u32(tv) * 1000 + u32(tv + 4) // 1000

        def ready():
            if net_ready(s, bool(wr)): w32(a, 1); w32(bad, 0); return 1
            return 0
        return pause("select", now + max(1, ms), lambda: net_ready(s, bool(wr)), ready)
    elif n == "recv":
        try: d = Net.socks[arg(0)].recv(min(arg(2), Net.left) if arg(0) == Net.film else arg(2)); Net.left -= len(d) if arg(0) == Net.film else 0; uc.mem_write(arg(1), d); r = len(d)
        except OSError: r = 0xFFFFFFFF
    elif n == "send":
        d = bytes(uc.mem_read(arg(1), arg(2)))
        if d.startswith((b"GET /Videos/", b"GET /Audio/")): Net.film = arg(0)
        try: Net.socks[arg(0)].sendall(d); r = arg(2)
        except OSError: r = 0xFFFFFFFF
    elif n == "closesocket": Net.socks.pop(arg(0)).close()
    elif n in ("CeSetThreadPriority", "AddVectoredExceptionHandler"): r = 1
    elif n == "LoadLibraryW": name = wstr(arg(0)); r = 0 if name in missing else handle(name); last_error = 126 if not r else 0
    elif n == "GetProcAddressW": name = wstr(arg(1)); r = 0 if name in missing else stub(name)
    # the decoder
    elif n in ("OMX_Init", "OMX_Deinit", "OMXR_SetLogMode"): pass
    elif n == "OMX_FreeHandle": Decoder.log.append(("freed", Decoder.state, sum(len(b) for b in Decoder.buffers.values())))
    elif n == "OMX_GetHandle":
        assert cstr(arg(1)) == "OMX.RENESAS.VIDEO.DECODER.H264"
        assert os.path.exists(os.path.join(DATA, "decoder.try")), "opened without the marker"
        c = Decoder.comp = alloc(0x80); Decoder.cb = arg(3); Decoder.state = 1; Decoder.inputs, Decoder.free_out, Decoder.held, Decoder.buffers = [], [], [], {0: [], 1: []}
        Decoder.ports = {0: [0x60, 0, 0, 0, 4, 2, 0x4000] + [0] * 17, 1: [0x60, 0, 1, 1, 6, 4, 1 << 20] + [0] * 17}      # small ones: pictures come in pieces
        for off, f in ((0x14, "omx.command"), (0x18, "omx.get"), (0x1C, "omx.set"), (0x38, "omx.allocate"), (0x3C, "omx.free"), (0x40, "omx.empty"), (0x44, "omx.fill")): w32(c + off, stub(f))
        w32(arg(0), c); Decoder.log.append(("opened",))
        if Decoder.broken: r = 0x80001000
    elif n == "omx.command": assert arg(1) == 0; omx_state(arg(2)) if arg(2) != 2 or Decoder.state == 3 else setattr(Decoder, "want_idle", True)
    elif n in ("omx.get", "omx.set"):
        what, a = arg(1), arg(2)
        if what == 0x01000004: w32(a + 8, 2, 0)
        elif what == 0x02000001:
            p = Decoder.ports[u32(a + 8)]
            if n == "omx.get": w32(a, *p)
            else:
                p[:] = struct.unpack("<24I", uc.mem_read(a, 96))
                if p[2]: p[6] = p[14] * p[15] * 3 // 2
    elif n == "omx.allocate":
        port, room = arg(2), arg(4)
        b = alloc(0x4C); data = alloc(room); w32(b, 0x4C, 0, data, room); w32(arg(1), b); Decoder.buffers[port].append(b)
        if sum(len(x) for x in Decoder.buffers.values()) == 10 and getattr(Decoder, "want_idle", False): Decoder.want_idle = False; omx_state(2)
    elif n == "omx.free":
        assert Decoder.state == 1, "buffers freed in state %d" % Decoder.state
        b = arg(2); Decoder.buffers[arg(1)].remove(b)
        spare.setdefault(sizes.pop(u32(b + 8)), []).append(u32(b + 8)); spare.setdefault(sizes.pop(b), []).append(b)
    elif n == "omx.fill": assert u32(arg(1) + 0x10) == 0; Decoder.free_out.append(arg(1)); decode()
    elif n == "omx.empty":
        b = arg(1); assert Decoder.state == 3
        Decoder.inputs.append((bytes(uc.mem_read(u32(b + 8), u32(b + 0x10))), u32(b + 0x38) | u32(b + 0x3C) << 32, u32(b + 0x40), b)); decode()
    # Qt
    elif n == "?fromWCharArray@QString@@SA?AV1@PBGH@Z": t = wstr(arg(1), arg(2)); a = alloc(2 * len(t) + 2); wput(a, t); w32(arg(0), a); r = arg(0)
    elif n.startswith("?utf16@"): r = u32(arg(0))
    elif n.startswith("?fromLocalFile"): w32(arg(0), u32(arg(1))); r = arg(0)
    elif n.startswith("?setSource"): props["source"] = wstr(u32(arg(1)))
    elif n == "??0QVariant@@QAA@H@Z": w32(arg(0), 1, arg(1)); r = arg(0)
    elif n == "??0QVariant@@QAA@ABVQString@@@Z": s = alloc(4); w32(s, u32(arg(1))); w32(arg(0), 2, s); r = arg(0)
    elif n.startswith("?setProperty"): props[cstr(arg(1))] = variant(arg(2)); r = 1
    elif n.startswith("?rootObject"): r = 0x7000F000
    elif n.startswith("?connect@"): links[cstr(arg(2))[1:]] = (arg(3), cstr(arg(4))[1:], arg(5)); w32(arg(0), 1); r = arg(0)
    elif n.startswith("?startTimer"): timers[len(timers) + 1] = [arg(1), now + arg(1), arg(0)]; r = len(timers)
    elif n.startswith("?killTimer"): timers[arg(1)][1] = NEVER
    elif n.startswith("?timerId"): r = u32(arg(0))
    elif n.startswith("?installEventFilter@QObject"): links["events"] = arg(1)
    elif n.startswith("?type@QEvent"): r = u32(arg(0))
    elif n.startswith("?key@QKeyEvent"): r = u32(arg(0) + 4)
    elif n.startswith("?isAutoRepeat@QKeyEvent"): r = u32(arg(0) + 8)
    elif n.startswith("?update@"): updates += 1
    elif n.startswith("?exec@"): return pause("exec", NEVER)
    elif n == "?getWidgetAttribute@QIVIBuiltInSystemUI@@QBA?AUSystemUI_LayoutInfo@@XZ": w32(arg(1), *layout); r = arg(1)
    elif n.startswith("?requestFullScreenView"): full_asked.append(now)
    elif n.startswith("?requestGetStartUp"): w32(arg(1), 0, 0, 0, 0); r = arg(1)
    elif n.startswith("?registerApp"): tiles.append(wstr(u32(arg(1))))
    # OpenGL ES
    elif n.startswith("gl"):
        Gl.calls[n] = Gl.calls.get(n, 0) + 1
        if n in ("glGetShaderiv", "glGetProgramiv"): w32(arg(2), 1)
        elif n == "glGetIntegerv": w32(arg(1), 7)
        elif n == "glGetVertexAttribiv": w32(arg(2), 0)
        elif n in ("glCreateShader", "glCreateProgram"): r = Gl.calls[n]
        elif n == "glGetUniformLocation": r = {"y": 1, "c": 2, "s": 3}[cstr(arg(1))]
        elif n in ("glEnable", "glDisable") and arg(0) == 0x0BE2: Gl.blend = n == "glEnable"
        elif n == "glBlendFuncSeparate": Gl.mix = tuple(arg(i) for i in range(4))
        elif n == "glGenTextures": w32(arg(1), *range(Gl.textures + 1, Gl.textures + 1 + arg(0))); Gl.textures += arg(0)
        elif n == "glActiveTexture": Gl.unit = arg(0) - 0x84C0
        elif n == "glBindTexture": Gl.bound[Gl.unit] = arg(1)
        elif n in ("glTexImage2D", "glTexSubImage2D"):
            w, h = (arg(3), arg(4)) if n == "glTexImage2D" else (arg(4), arg(5)); Gl.tex[Gl.bound[Gl.unit]] = (w, h, arg(6), arg(8))
        elif n == "glVertexAttribPointer" and arg(0) == 0: Gl.corners = arg(5)
        elif n == "glDrawArrays" and arg(0) == 5:
            w, h, _k, a = Gl.tex[11]; ms = Own.which(a, Gl.tex[12][3], w, h) if missing else u32(a); Gl.size = struct.unpack("<16f", uc.mem_read(Gl.corners, 64))
            if not Gl.shown or Gl.shown[-1][1] != ms:
                Gl.shown.append((now, ms))
                if len(Gl.shown) % 40 == 1 and not missing:                 # all of it: the picture and nothing from beside it
                    y, uv = bytes(uc.mem_read(a, w * h)), bytes(uc.mem_read(Gl.tex[12][3], w * h // 2))
                    assert w == 736 and set(y[4:]) == {ms // 40 & 255} and uv == bytes((i & 1) * 100 + 50 for i in range(w)) * (h // 2), "a damaged picture"
        elif n == "glDrawArrays": Gl.shapes += arg(2); Gl.quads.append(bytes(uc.mem_read(Gl.corners + 44 * arg(1), 44 * arg(2))))
    # sound: played at the speed of the clock
    elif n == "waveOutOpen": w32(arg(0), 77); f = struct.unpack("<HHI", uc.mem_read(arg(2), 8)); Car.opened, Car.end = f[2], now; Car.log.append(("open", arg(1), f[2]))
    elif n in ("waveOutPrepareHeader", "waveOutUnprepareHeader"): pass
    elif n == "waveOutReset": wave_done.clear(); Car.end = now
    elif n == "waveOutWrite":
        a, length = u32(arg(1)), u32(arg(1) + 4); begin = max(Car.end, now); Car.end = begin + length / 4 / Car.opened * 1000
        Car.writes.append((begin, bytes(uc.mem_read(a, length)))); wave_done.append((Car.end, arg(1)))
    elif n == "waveOutClose": Car.log.append(("close", now))
    # QtVictoriaIF
    elif n.startswith("?GetInstance@QVICIF"): r = 0x7000F100
    elif "@QVICIFStreamCore@@" in n and not n.startswith("?GetInstance"):
        assert current is gui, "the network framework is called on another thread than the window's"
        if n.startswith("?SetOn"): assert not Net.cb; Net.cb = arg(1); r = 1
        elif n.startswith("?SetOff"): Net.cb = 0; r = 1
        elif n.startswith("?RequestStreamConnection"): Net.calls.append(("register", bytes(uc.mem_read(u32(arg(1)), u32(arg(1) + 4))).decode())); r = 1
        else:
            Net.calls.append(("control", arg(1))); r = 1
            if arg(1) == 0: later(u32(u32(Net.cb) + 8), Net.cb, 0, 0, 0)
    elif n.startswith("?SetOnEventCallback"): Car.listener = arg(1); r = 1
    elif n.startswith("?RequestSetNowPlayingInfo@QVICIFBuiltInDIM"):
        assert current is not gui and not [1 for o in locks.values() if o and o[0] is current], "the driver display is called on the window's thread, or with a lock"
        said = []
        for i in range(1, 6):
            p, k = u32(arg(i)), u32(arg(i) + 4); b = bytes(uc.mem_read(p, k)) if k else b""
            assert not k or (k > 1 and b.find(0) == k - 1), "a length that does not count the 0 at the end: %r" % b
            said.append(b[:-1].decode())
        d = open(real(said[4]), "rb").read() if said[4] else None      # the car reads it now
        assert d is None or 8 <= len(d) <= 153599
        Car.display.append(Told(now, said[:4], said[4].rpartition("\\")[2], Image.open(io.BytesIO(d)).size if d else None, d)); r = 1
    elif n.startswith("?AddEventCallback@QVICIFHUInfo"): Car.hu = arg(1); r = 1
    elif n.startswith("?RequestAudioOutputE"):               # it asks the listener, on the same thread, before it returns
        uc.reg_write(R[0], Car.listener); uc.reg_write(R[1], int(Car.sound_free)); uc.reg_write(UC_ARM_REG_PC, u32(u32(Car.listener) + 16)); return
    elif n.startswith("?GetWaveDeviceId"): w32(arg(2), 5); r = 1
    elif n.startswith("?ReportStoppedOut"): Car.told += 1; r = 1
    elif n.startswith(("?RequestSetMuteStatus", "?SetOff")): r = 1
    elif n.startswith("??0"): r = arg(0)
    uc.reg_write(R[0], r & 0xFFFFFFFF)


uc.hook_add(UC_HOOK_CODE, on_call, begin=STUBS, end=STUBS + 0xEFFF)


# ---- Qt's side of the signals: the slot is found by name in the program's hand-written meta-object, as Qt does it ----
def slot_id(receiver, name):
    meta = call(u32(u32(receiver)), receiver)
    strings, data = u32(meta + 4), u32(meta + 8)
    text = lambda i: bytes(uc.mem_read(strings + 16 * i + i32(strings + 16 * i + 12), i32(strings + 16 * i + 4))).decode()
    count, at = u32(data + 16), u32(data + 20)
    for i in range(count):
        if text(u32(data + 4 * (at + 5 * i))) + "()" == name: return i, u32(meta + 12)
    raise SystemExit("no slot " + name)


ids = {}


def emit(signal, *values):
    receiver, slot, _how = links[signal]
    if signal not in ids: ids[signal] = slot_id(receiver, slot)
    a = SCRATCH
    w32(a, 0, *[a + 64 + 4 * i for i in range(len(values))])
    if values: w32(a + 64, *values)
    call(ids[signal][1], receiver, 0, ids[signal][0], a)


def advance(ms):
    """lets the unit run for this long; the screen takes a frame 60 times a second"""
    global now, updates, next_frame
    end = now + ms
    while True:
        while pending: threads.append(Thread(*pending.pop(0), "callback"))
        while born:
            fn, a, reserve = born.pop(0)
            t = Thread(fn, (a,), "thread %d" % len(all_threads), reserve); threads.append(t); all_threads.append(t)
        for x in [x for x in wave_done if x[0] <= now]: wave_done.remove(x); w32(x[1] + 16, u32(x[1] + 16) | 1)
        ran = False
        for t in list(threads):
            if t.wake <= now or (t.on and t.on()):
                then, t.on, t.then = t.then, None, None
                run(t, then() if then else None); ran = True
        for i, t in list(timers.items()):
            if t[1] <= now: t[1] = now + t[0]; w32(SCRATCH + 128, i); call(u32(u32(t[2]) + 4 * TIMER_EVENT), t[2], SCRATCH + 128)
        if updates and now >= next_frame: updates = 0; next_frame = now + 1000 / 60; Gl.shapes = 0; Gl.quads = []; emit("afterRendering()"); emit("frameSwapped()")
        if ran and any(t.wake <= now or (t.on and t.on()) for t in threads) or born or pending: continue
        if now >= end: return
        soon = [end] + [t.wake for t in threads if t.wake > now] + [t[1] for t in timers.values() if t[1] > now] + [x[0] for x in wave_done] + ([next_frame] if updates else [])
        now = max(now + .01, min(soon) if not Net.waits else min(min(soon), now + 2)); Net.waits = False


def until(what, ms=20000):
    end = now + ms
    while now < end:
        if what(): return True
        advance(50)
    return bool(what())


def place(state):
    global layout
    layout = {2: (0, 0, 0, 0, 0, 0, 2), 3: (8, 320, 748, 576, 8, 499, 3), 4: (10, 56, 748, 856, 10, 56, 4)}[state]
    emit("notifyWillSetWidgetState()"); advance(100); emit("notifyDidSetWidgetState()"); advance(100)


def tap_on(s, last=False): tap(*map(int, where(s, last)))
def tap(x, y): emit("finger(int,int,int)", 0, x, y); advance(80); emit("finger(int,int,int)", 1, x, y); advance(40)
def car_button(code, kinds=(6, 7), repeated=0, wait=40):
    """a button of the car, as the unit's Qt gives it to the window: 6 down, 7 up. What the app answers: 1, it was for us"""
    shell, r = links["events"], 0
    for kind in kinds: w32(SCRATCH + 192, kind, code, repeated); r = call(u32(u32(shell) + 4 * EVENT_FILTER), shell, 0, SCRATCH + 192) & 0xFF
    advance(wait); return r


PLAY, PREV, NEXT = 0x01000086, 0x01000082, 0x01000083


def tell_car(who, slot, *a): call(u32(u32(who) + 4 * slot), who, *a)


def unit_memory(name, n):
    """as the unit makes it: its size first, then what a program gets to see. Returns the address of that"""
    a = shared[name] = alloc(n + 4); w32(a, n); return a + 4


def car_says(word, slow=0):
    """HMIManager calls a function of the car's own Android Auto: written word by word over the call before; the memory keeps it"""
    a = shared["UI_FUNCDB_QUEUE_FUNCTION_00"] + 4
    for i, v in enumerate((0x210000, word)): w32(a + 16 + 4 * i, v); advance(slow)


def the_log():
    d = os.path.join(DATA, "logs")
    return "".join(open(os.path.join(d, f), encoding="latin-1", newline="").read() for f in sorted(os.listdir(d)) if f.endswith(".log"))


EVENT_FILTER, TIMER_EVENT, SCRATCH, all_threads, fails = 5, 6, alloc(256), [], []


def check(what, ok, detail=""):
    print(("ok    " if ok else "FAIL  ") + what + ("" if ok else "  -> %s" % (detail,)))
    if not ok: fails.append(what)


def start(state=3):
    global layout, gui
    layout = {3: (8, 320, 748, 576, 8, 499, 3), 4: (10, 56, 748, 856, 10, 56, 4)}[state]
    cmd = alloc(256); wput(cmd, '0x00000004 0x000000e8 "" "" 0:3:1:0:0x0a:2')
    gui = Thread(base + entry, (1, 0, cmd), "GUI"); all_threads.append(gui)
    check("start-up reaches the event loop", run(gui) == "exec" and props["source"].endswith("\\app\\qml\\main.qml"))
    advance(2500)


# ---- the measurement: which moment of the clip is heard at a time, found by the samples themselves ----
def heard(first_ms, pcm):
    """[(from, to, the clip's time minus the clock)] for each stretch of sound"""
    out, at = [], None
    for begin, d in Car.writes:
        s = array.array("h", d)
        near = lambda k: 0 <= k and 2 * k + 960 <= len(pcm) and all(abs(s[i] - pcm[2 * k + i]) <= 6 for i in range(0, 960, 7))
        if at is None or not near(at):
            if not any(s): at = None; continue               # silence at the end
            at = next((k for k in range(0, len(pcm) // 2 - 480) if abs(s[0] - pcm[2 * k]) <= 6 and abs(s[1] - pcm[2 * k + 1]) <= 6 and near(k)), None)
            if at is None: continue
        out.append((begin, begin + 10, first_ms + at / 48 - begin)); at += 480
    return out


def sync(first_ms, pcm, since=0):
    """how much later than its sound each picture has come, in ms"""
    parts, late = heard(first_ms, pcm), []
    for t, ms in Gl.shown[since:]:
        d = next((d for a, b, d in parts if a <= t < b), None)
        if d is not None: late.append(t + d - ms)
    return late


MIDDLE3, MIDDLE4 = (8 + 374, 499 + 198), (10 + 374, 56 + 428)
CLIP = "Test clip from USB"


def play_whole(times, first_ms, pcm):
    n, w0 = len(Gl.shown), len(Car.writes)
    tap_on(CLIP)
    check("play: it begins", until(lambda: "[player] begins" in the_log()[-4000:] and Car.writes[w0:], 9000), the_log()[-1500:])
    end = until(lambda: "to the end" in the_log() and not Car.writes[-1][0] > now - 400, 20000); advance(1500)
    got = [ms for _, ms in Gl.shown[n:]]
    check("every picture but the decoder's last two is shown, once and in order: %d of %d" % (len(got), len(times)), end and got == times[:len(got)] and len(got) >= len(times) - 3, (len(got), got[:6], times[:6]))
    late = sync(first_ms, pcm, n + 1)                     # but the first, which is shown as a still until the sound begins
    check("each with its sound: %.0f to %.0f ms after it" % (min(late), max(late)), len(late) > len(got) - 12 and min(late) > -5 and max(late) < 35, late[:20])
    check("the decoder is given back", Decoder.log[-1] == ("freed", 1, 0) if not missing else not Decoder.log and "own decoder closed" in the_log(), Decoder.log[-1:])


def story_own():
    """an IHU 3.0: no decoder of the unit, so the app's own makes the pictures, which come in another order than they are shown"""
    times, first, pcm = clip("a.ts", make_clip.FILM); Own.learn(os.path.join(STICK, "a.ts"), times)
    start(4); play_whole(times, first, pcm)
    check("no marker is left for a decoder that is not shared", not os.path.exists(os.path.join(DATA, "decoder.try")))
    n = len(Gl.shown); tap_on(CLIP); check("once more", until(lambda: len(Gl.shown) > n + 30, 9000), the_log()[-1500:])
    place(2); advance(1500); n = len(Gl.shown); advance(400); check("left in the middle: it ends", len(Gl.shown) == n and the_log().count("own decoder closed") == 2, the_log()[-900:])


def story_own_slow():
    """a processor that is too slow for it: 55 ms for a picture that is on the screen for 40"""
    at = int(re.search(r"\sown_quick\s+([0-9a-f]{8,16})\s", open(os.path.join(HERE, "build", "ihu", "Senstream.map")).read())[1], 16) & ~1
    uc.hook_add(UC_HOOK_CODE, lambda *_: pause("decoding", now + 55), begin=at, end=at)      # called before each picture
    times, first, pcm = clip("a.ts", make_clip.FILM); Own.learn(os.path.join(STICK, "a.ts"), times)
    start(4); tap_on(CLIP); check("it begins", until(lambda: len(Gl.shown) > 5, 9000), the_log()[-1500:]); until(lambda: "own decoder closed" in the_log(), 25000)
    whole = [ms for _, ms in Gl.shown if ms >= 0]      # the others were left unsmoothed to save time: ffmpeg has none like them
    check("the pictures stay in their order", len(whole) > 20 and whole == sorted(set(whole)), whole)
    check("more than half of them are shown: %d of %d" % (len(Gl.shown), len(times)), len(Gl.shown) > len(times) / 2)
    check("the film goes on to its end", whole[-1] >= times[-1] - 1000 or Gl.shown[-1][0] - Gl.shown[0][0] > 7000, (whole[-3:], times[-1]))
    w = [t for t, _ in Car.writes]; check("the sound has no gap", max(b - a for a, b in zip(w, w[1:])) < 30, max(b - a for a, b in zip(w, w[1:])))
    late = sync(first, pcm, 1); check("the pictures are at most %.0f ms late" % max(late), max(late) < 250, late)


UPDATE_LIST = re.search(r"(?m)^UpdateList\s*=\s*([^\s;]*)", open(os.path.join(HERE, "app.conf"), encoding="utf-8").read())      # empty or gone: the app does not ask
UPDATE_HOST = UPDATE_LIST and UPDATE_LIST[1] and UPDATE_LIST[1].split("//")[1].split("/")[0]


def update_checked():
    """at every start the app reads the update list once, signed in or not. Then what comes after is looked at without it"""
    if not UPDATE_HOST: advance(10000); check("without a list nothing goes online at start", not Net.calls and not Net.permits, Net.calls); return
    done = until(lambda: "[update]" in the_log(), 20000)
    advance(10000)                                      # the network is given back after a quiet while
    only = all(c[1] in ("https://%s:443/" % UPDATE_HOST, UPDATE_HOST) for c in Net.calls if c[0] in ("register", "name")) and Net.permits <= {(17, 53), (6, 443)}
    check("at start the app goes online only for the update list", done and only, (Net.calls, Net.permits, the_log()[-600:]))
    Net.calls.clear(); Net.permits.clear()


def story_film():
    """clips as Jellyfin makes them; both places, pause"""
    times, first, pcm = clip("b.ts", make_clip.FILM); clip("a.ts", make_clip.PLAIN); open(os.path.join(STICK, "._a.ts"), "w").close()
    start(3)
    check("the page knows its place, and which part of it is for the unit", [props[k] for k in ("safeX", "safeY", "safeWidth", "safeHeight", "freeY")] == [8, 320, 748, 576, 499], props)
    check("it asks for the full screen, and leaves OpenGL as it was", sees("Open in full screen") and not Gl.blend and Gl.mix == (7, 7, 7, 7), screen())
    tap(100, 600); check("a touch beside the button does nothing", not full_asked and not Decoder.log)
    x, y = map(int, where("Full screen", True)); emit("finger(int,int,int)", 0, x, y); check("the button for the full screen asks the unit for it as the finger lands", len(full_asked) == 1)
    place(4); emit("finger(int,int,int)", 1, x, y); advance(100); check("the finger is lifted after the change: the window stayed, and nothing is pressed", "[view] window hidden" not in the_log() and len(full_asked) == 1 and not Decoder.log, the_log()[-900:])
    update_checked(); check("nothing else goes online before the user connects", sees("Connect to Server") and not Net.calls and not Net.permits, Net.calls)
    tap_on(CLIP); check("play: the first clip by name", until(lambda: len(Gl.shown) > 20, 9000) and "clip 1 of 2" in the_log(), the_log()[-1500:])
    l, t, _, _, r_, _, _, _, _, b = Gl.size[:10]
    check("the driver display has the clip, without the name of its file", Car.display and {(*x.lines, x.name) for x in Car.display} == {("Senstream", "", "", "Test clip", "")}, Car.display)
    check("the picture fills the width, in the middle", (round(l), round(r_)) == (10, 758) and abs((t + b) / 2 - 484) < 1 and abs((r_ - l) / (b - t) - 736 / 416) < .01, Gl.size)
    advance(3600); check("the buttons have gone", Gl.shapes == 0, Gl.shapes); n = Gl.calls["glDrawArrays"]; k = len(Gl.shown); advance(1000)
    check("only the picture is drawn then, at the pace of the screen: %d times, %d pictures" % (Gl.calls["glDrawArrays"] - n, len(Gl.shown) - k), 55 <= Gl.calls["glDrawArrays"] - n <= 62 and 24 <= len(Gl.shown) - k <= 26)
    tap(*MIDDLE4); advance(400); check("the first touch only brings them back", ("close",) not in [x[:1] for x in Car.log] and sees("Test clip"), Gl.shapes)
    tap(*MIDDLE4); advance(300); n, w = len(Gl.shown), len(Car.writes); advance(2000)
    check("the second one pauses: picture and sound stand", Car.log[-1][0] == "close" and len(Gl.shown) <= n and len(Car.writes) == w, (Car.log, len(Gl.shown) - n))
    tap(*MIDDLE4); advance(600); check("and goes on", len(Gl.shown) > n + 8, len(Gl.shown) - n)
    check("the car's play button is for the app, and pauses", car_button(PLAY) == 1); advance(300); n = len(Gl.shown); advance(1000); check("the picture stands", len(Gl.shown) == n, len(Gl.shown) - n)
    car_button(PLAY, (6,), 1); advance(600); check("a button that is held does not count again", len(Gl.shown) == n, len(Gl.shown) - n)
    car_button(PLAY, (7,)); advance(600); check("a press of which only the end is told counts, and it goes on", len(Gl.shown) > n + 8, len(Gl.shown) - n)
    check("another key is not for the app", car_button(0x01000013) == 0)
    place(3); check("made small it goes on, in the middle of the whole place", round(Gl.size[0]) == 8 and abs((Gl.size[1] + Gl.size[13]) / 2 - 608) < 1 and Gl.size[13] - Gl.size[1] > 400, Gl.size)
    n = len(full_asked); tap(8 + 748 - 44, 499 + 42); advance(400); tap(8 + 748 - 44, 499 + 42); check("there is a button for the full screen over the film too", len(full_asked) > n)
    until(lambda: "to the end" in the_log() and Decoder.log[-1][0] == "freed", 15000); advance(1500)
    check("at the end the decoder is given back", Decoder.log[-1] == ("freed", 1, 0), Decoder.log[-1])
    check("its marker is gone", not os.path.exists(os.path.join(DATA, "decoder.try")))
    check("no picture was left out", " 0 left out" in the_log().rpartition("[player] at")[2], the_log().rpartition("[player] at")[2])
    print("---- the second clip"); place(4); play_whole(times, first, pcm)
    check("nor by the pause: what was not heard came again", " 0 left out" in the_log().rpartition("[player] at")[2])
    check("it was the other one", "clip 2 of 2" in the_log())
    advance(6000); check("the logs are on the stick", [f for f in os.listdir(STICK) if f.startswith("view-")] == ["view-0001.log"], os.listdir(STICK))
    print("---- zoomed"); n = len(Gl.shown); tap_on(CLIP); until(lambda: len(Gl.shown) > n + 20, 9000); advance(3600)
    for what, wide, high, u, v in (("a third of the way", 748, 422.78 + (856 - 422.78) / 3, .1274, 0), ("the whole height", 748, 856, .2531, 0), ("all of it again", 748, 422.78, 0, 0)):
        tap(*MIDDLE4); tap(*MIDDLE4); advance(600); s = Gl.size      # left, top, u, v of the first corner, and of the last
        check("two quick taps: " + what, all(abs(a - b) < .6 for a, b in zip((s[12] - s[0], s[13] - s[1], (s[1] + s[13]) / 2), (wide, high, 484))) and all(abs(a - b) < .001 for a, b in zip((s[2], s[3], s[14], s[15]), (u, v, 1 - u, 1 - v))) and Gl.shapes == 0, (s, Gl.shapes))


def story_plain():
    """no B-pictures, from a decoder that does not pass the times on"""
    times, first, pcm = clip("a.ts", make_clip.PLAIN)
    start(4); play_whole(times, first, pcm)


def story_silent():
    """the car does not give its sound"""
    times, _, _ = clip("a.ts", make_clip.FILM); Car.sound_free = False
    start(4); tap_on(CLIP); until(lambda: Decoder.log and Decoder.log[-1][0] == "freed", 25000)
    got = Gl.shown
    check("the pictures come all the same: %d of %d" % (len(got), len(times)), [ms for _, ms in got] == times[:len(got)] and len(got) >= len(times) - 3, len(got))
    d = [t - ms for t, ms in got[20:]]; check("evenly, by the ticks (within %.0f ms)" % (max(d) - min(d)), max(d) - min(d) < 25)
    check("nothing is played, and the page says why", not Car.writes and "No sound" in the_log() or "no sound" in the_log())


def story_taken():
    """another source takes the sound; the car drives off"""
    times, first, pcm = clip("a.ts", make_clip.FILM)
    start(4); tap_on(CLIP); until(lambda: len(Gl.shown) > 40, 9000)
    Car.sound_free = False; tell_car(Car.listener, 6, 0); t = now; advance(300)
    check("silent at once, and the car is told", Car.log[-1][0] == "close" and Car.log[-1][1] - t < 30 and Car.told == 1, (Car.log, Car.told, t))
    n = len(Gl.shown); advance(1000); check("the film waits, and says so", len(Gl.shown) == n and sees("another source"), screen())
    Car.sound_free = True; tell_car(Car.listener, 6, 1); k = len(Gl.shown); advance(1500); late = sync(first, pcm, k)
    check("when the sound comes back it goes on by itself, still with its sound: %.0f to %.0f ms after it" % (min(late or [99]), max(late or [99])), len(late) > 25 and min(late) > -5 and max(late) < 35 and not sees("another source"), late[:9])
    car_button(PLAY); advance(300); n = len(Gl.shown); advance(400)
    check("paused by hand", len(Gl.shown) == n, len(Gl.shown) - n)
    Car.sound_free = False; tell_car(Car.listener, 6, 0); advance(300)
    Car.sound_free = True; tell_car(Car.listener, 6, 1); advance(1000)
    check("paused by hand: stays paused when the sound comes back", len(Gl.shown) == n, len(Gl.shown) - n)
    car_button(PLAY); advance(600); check("until play is pressed", len(Gl.shown) > n + 8, len(Gl.shown) - n)
    Car.sound_free = False; tell_car(Car.listener, 6, 0); advance(300); n = len(Gl.shown); advance(400)
    check("taken again: waits, and says so", len(Gl.shown) == n and sees("another source"), screen())
    tell_car(Car.hu, 2, 3, 1); advance(600); n = len(Gl.shown); goes = the_log().count("[player] goes on")
    Car.sound_free = True; tell_car(Car.listener, 6, 1); advance(1200)
    check("driving when the sound comes back: it ends, and the decoder is given back", len(Gl.shown) == n and the_log().count("[player] goes on") == goes and Decoder.log[-1] == ("freed", 1, 0) and sees("parked"), (len(Gl.shown) - n, Decoder.log[-1], screen()))
    o = Decoder.log.count(("opened",)); tap(*MIDDLE4); advance(1500); check("and cannot be started", Decoder.log.count(("opened",)) == o)
    tell_car(Car.hu, 2, 0, 0); advance(500); check("standing again: it does not start by itself", Decoder.log.count(("opened",)) == o)
    tap(*MIDDLE4); check("standing it can", until(lambda: Decoder.log.count(("opened",)) == o + 1, 5000))


def story_handover():
    """another source takes the sound while nothing plays here, and the car does not give it back at the first question"""
    clip("a.ts", make_clip.FILM)
    start(4); tap_on(CLIP); until(lambda: len(Gl.shown) > 40, 9000); tap(*MIDDLE4); advance(500)
    check("paused: the sound is still ours", Car.log[-1][0] == "close" and Car.told == 0, (Car.log, Car.told))
    Car.sound_free = False; tell_car(Car.listener, 6, 0); advance(300)
    check("taken while nothing plays: the car is told, once", Car.told == 1, Car.told)
    n = len(Car.writes); tap(*MIDDLE4); advance(700)
    check("the first question is refused: no sound yet", len(Car.writes) == n)
    Car.sound_free = True
    check("it is asked again, and the film has its sound", until(lambda: len(Car.writes) > n + 50, 3000) and "No sound" not in the_log(), the_log()[-500:])


def story_backing():
    """the reversing camera comes up while a film plays: it waits, and goes on when the camera is gone"""
    info = unit_memory("UI_FUNCDB_SHAREDINFO_MEMORY", 0x43C4); wput(info + 0x88, "ANDROIDAUTO"); w32(info + 0x80, 1)
    q = unit_memory("UI_FUNCDB_QUEUE_FUNCTION_00", 0x2010); w32(q, 0x2000); w32(q + 16, 0x210000, 0)
    Car.mode = 6; clip("a.ts", make_clip.PLAIN); start(4); advance(2500); tap_on(CLIP); check("a word from before the app was there is no news", until(lambda: len(Gl.shown) > 40, 9000), screen())
    still = lambda: (advance(300), len(Gl.shown), advance(1000), len(Gl.shown))
    waits = lambda: (lambda x: x[1] == x[3])(still())
    goes = lambda: until(lambda k=len(Gl.shown): len(Gl.shown) > k + 20, 3000)
    Car.mode = 1; advance(1000); car_says(4); check("the camera was up when the very first film began: that is not taken for the normal picture", until(lambda k=len(Gl.shown): len(Gl.shown) > k + 60, 9000), screen())
    w32(q + 16, 0x210004, 0); advance(50); w32(q + 16, 0x210000); advance(1); w32(q + 20, 4); advance(100); check("a call that is still being written is not taken for a 0", goes())
    car_says(0); t = now; a = len(Car.log); advance(100); check("R is chosen: the film waits before the camera is there, and says why", waits() and sees("Paused while backing") and Car.log[a][0] == "close", (screen(), Car.log[a:]))
    Car.mode = 6; advance(9000); check("as long as the camera is up", waits())
    Car.mode = 1; advance(4000); check("the display's mode is back, but the camera is still there until the car says so: seen in a car", waits())
    car_says(4); check("and goes on by itself", goes() and not sees("while backing"), screen())
    Car.mode = 6; check("R once more, without a word: the display's mode tells", waits()); Car.mode = 1; check("on again", goes())
    car_says(1); check("no mode, but words", waits()); car_says(4); check("on again after a word too", goes())
    tap(100, 200); tap(40, 100); advance(1500); tap_on(CLIP); check("the clip from the start, before it is at its end", goes())
    car_says(0); advance(500); Car.mode = 6; advance(1000); Car.mode = 1; advance(20000); check("the word that it is over does not come", waits()); check("after half a minute it goes on without", until(lambda k=len(Gl.shown): len(Gl.shown) > k + 20, 15000)); car_says(4)
    tap(100, 200); tap(*MIDDLE4); check("paused by hand", waits()); Car.mode = 6; advance(1500); Car.mode = 1; check("it stays paused after the camera", waits()); tap(*MIDDLE4); check("until play is pressed", goes())
    tap(100, 200); tap(40, 100); advance(1500); tap_on(CLIP); check("and once more", goes())
    Car.mode = 6; advance(1000); car_button(PLAY, wait=0); car_button(PLAY); advance(500); Car.mode = 1; check("play and pause pressed at once meanwhile: the pause is the driver's now", waits()); tap(*MIDDLE4); check("and play goes on", goes())
    Car.mode = 6; advance(1000); Car.sound_free = False; tell_car(Car.listener, 6, 0); advance(300); Car.mode = 1; check("another source took the sound meanwhile: it stays paused", waits()); Car.sound_free = True; tell_car(Car.listener, 6, 1); check("and goes on when the sound comes back", goes())
    tap(100, 200); tap(40, 100); advance(1500); tap_on(CLIP); check("the clip from the start", goes())      # it may be at its end by now
    Car.sound_free = False; tell_car(Car.listener, 6, 0); advance(300); Car.mode = 6; advance(500); Car.sound_free = True; tell_car(Car.listener, 6, 1); advance(500); check("sound comes back while the camera is up: it still waits", waits()); Car.mode = 1; check("and goes on after the camera", goes())
    tell_car(Car.hu, 2, 3, 1); advance(1000); check("driving still ends it", sees("parked"), screen()); tell_car(Car.hu, 2, 0, 0)
    tap(40, 100); advance(500); car_says(0); advance(500); tap_on(CLIP); check("a word while nothing played does not hold up the next film", until(lambda k=len(Gl.shown): len(Gl.shown) > k + 60, 9000), screen()); tap(100, 200); tap(40, 100); advance(500)
    car_says(4); advance(500); car_says(0); Car.mode = 6; advance(500); tap_on(CLIP); advance(3000); check("a film that is started under the camera waits", waits(), screen()); Car.mode = 1; advance(2000); check("until the car says that it is over", waits()); car_says(4); check("then it plays", goes())
    q1 = unit_memory("UI_FUNCDB_QUEUE_FUNCTION_01", 0x2010); w32(q1, 0x2000); w32(q1 + 16, 0x210000, 0); wput(info + 0x88 + 128, "ANDROIDAUTO"); w32(info + 0x80, 2); advance(2500); check("a 0 that is found late is no news by itself", goes())
    Car.mode = 6; advance(1500); Car.mode = 1; advance(3000); check("but with the camera it is: the word that it is over is waited for", waits()); w32(q1 + 20, 4); check("and heard", goes()); tap(100, 200); tap(40, 100); advance(500)
    check("nothing of it stays on the disk", not os.path.exists(os.path.join(DATA, "mode.try")))


def story_covered():
    """films that start while the reversing camera is up already, and the car's last word is an old one: its picture must not stay the normal one"""
    info = unit_memory("UI_FUNCDB_SHAREDINFO_MEMORY", 0x43C4); wput(info + 0x88, "ANDROIDAUTO"); w32(info + 0x80, 1)
    q = unit_memory("UI_FUNCDB_QUEUE_FUNCTION_00", 0x2010); w32(q, 0x2000); w32(q + 16, 0x210000, 4)
    plays = lambda ms=5000: until(lambda k=len(Gl.shown): len(Gl.shown) > k + 20, ms)
    waits = lambda: (advance(300), len(Gl.shown), advance(1000), len(Gl.shown))[1::2]
    stands = lambda: (lambda x: x[0] == x[1])(waits())
    again = lambda: (tap(100, 200), tap(40, 100), advance(1000), tap_on(CLIP))
    Car.mode = 6; clip("a.ts", make_clip.PLAIN); start(4); advance(2500); tap_on(CLIP); check("a film starts under the camera, the last word is an old 4", plays(9000), screen())
    Car.mode = 1; advance(1000); car_says(3); check("the next word that nothing covers makes it go on", plays(), screen())
    Car.mode = 6; again(); advance(2000); Car.mode = 1; advance(1000); car_says(4); check("the same for the next film", plays(), screen())
    Car.mode = 6; again(); advance(2000); car_says(3); advance(1500); Car.mode = 1; check("a word from before the display changed ends nothing: which picture is the camera's is not known, so it waits", stands()); tap(*MIDDLE4); check("until play is pressed", plays(), screen())
    Car.mode = 1; again(); advance(2000); car_says(4); advance(1500); Car.mode = 6; advance(4000); check("nor does it let a film play behind the camera", stands()); Car.mode = 1; check("which goes on after it", plays(), screen())
    car_says(0); advance(300); Car.mode = 6; advance(1500); check("a whole time in reverse: it waits", stands()); Car.mode = 1; advance(1500); check("until the word", stands()); car_says(4); check("and goes on", plays())
    Car.mode = 6; again(); advance(2000); check("now the normal picture is known: a film under the camera waits", stands(), screen()); Car.mode = 1; check("and goes on after it", plays(), screen())


def story_broken():
    """no stick; the closed unexpectedly in the decoder; it does not open; then it does"""
    open(os.path.join(DATA, "decoder.try"), "w").write("1"); missing.add("?GetInstance@QVICIFBuiltInDIM@@SAPAV1@XZ"); open(os.path.join(DATA, "mode.try"), "w").write("1")
    start(4); tap_on(CLIP); advance(300); check("after a run that ended there play only warns", sees("closed unexpectedly") and not Decoder.log, screen())
    tap(*MIDDLE4); advance(500); check("without a stick it says what is needed", sees("USB stick") and not Decoder.log, screen())
    clip("a.ts", make_clip.PLAIN); Car.memory = 3 << 20; tap(*MIDDLE4); advance(500); check("without memory for the smallest buffer it says so", sees("Not enough memory") and not Decoder.log, screen())
    Decoder.broken, Car.memory = 1, 8 << 20
    tap(*MIDDLE4); check("a decoder that does not open: the page says so, the sound goes on", until(lambda: sees("error decoding"), 9000) and until(lambda: len(Car.writes) > 100, 3000), screen())
    check("with half of the memory it plays, and the log says so", "gives only 7168 kB to fetch ahead into, not 14336" in the_log(), the_log()[-900:])
    check("the display is not asked for its mode when the app ended there before", "its mode: it is left alone" in the_log() and not Car.asked_mode, Car.asked_mode)
    check("no marker stays behind", not os.path.exists(os.path.join(DATA, "decoder.try")))
    until(lambda: "to the end" in the_log(), 15000); advance(4000); Decoder.broken = 0; n = len(Gl.shown)
    if sees(CLIP): tap_on(CLIP)
    else: tap(*MIDDLE4)
    check("the next time it works", until(lambda: len(Gl.shown) > n + 20, 9000), screen())
    check("a unit without the driver display is left alone, and that is said once", not Car.display and the_log().count("[dim]") == 1 and "cannot be reached" in the_log(), the_log()[-900:])


def story_leave():
    """the app leaves the screen at every bad moment"""
    clip("a.ts", make_clip.FILM); start(4)
    for ms in (0, 30, 150, 400, 900, 2500):
        tap_on(CLIP); advance(ms); place(2); advance(1500); o = Decoder.log.count(("opened",)); f = sum(x[0] == "freed" for x in Decoder.log); w = len(Car.writes); advance(400)
        check("left %4d ms after play: decoder given back, silent" % ms, o == f and len(Car.writes) == w and not os.path.exists(os.path.join(DATA, "decoder.try")), (o, f, Decoder.log[-4:]))
        place(4); advance(200)
    n = len(Gl.shown); tap_on(CLIP); check("it still plays afterwards", until(lambda: len(Gl.shown) > n + 20, 9000), the_log()[-1500:])


def story_dry():
    """a connection that is too slow, and Automatic quality. The server is a made-up one, and the bytes come by the unit's clock: how fast this computer is does not matter"""
    asked, told, film, song = [], [], "f" * 32, "5" * 32
    make_clip.run(["-f", "lavfi", "-i", "testsrc2=s=736x416:r=25:d=70", "-f", "lavfi", "-i", "anoisesrc=r=48000:a=0.3:seed=5:d=70"] + make_clip.video(make_clip.FILM) + make_clip.SOUND, os.path.join(OUT, "film.ts"))
    subprocess.check_call(["ffmpeg", "-v", "error", "-y", "-i", os.path.join(OUT, "film.ts"), "-map", "0:a", "-b:a", "192k", os.path.join(OUT, "song.mp3")])
    data = {"/Videos/": open(os.path.join(OUT, "film.ts"), "rb").read(), "/Audio/": open(os.path.join(OUT, "song.mp3"), "rb").read()}
    items = {film: {"Id": film, "Name": "Slow Film", "Type": "Movie", "MediaType": "Video", "RunTimeTicks": 6000 * 10 ** 7,
                    "MediaStreams": [{"Index": k, "Type": t, "DisplayTitle": n} for k, t, n in ((1, "Audio", "One"), (2, "Audio", "Two"), (3, "Subtitle", "Three"))]},
             song: {"Id": song, "Name": "Slow Song", "Type": "Audio", "MediaType": "Audio", "RunTimeTicks": 70 * 10 ** 7}}

    class Made(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def log_message(self, *a): pass
        def answer(self, d): self.send_response(200); self.send_header("Content-Length", str(len(d))); self.end_headers(); self.wfile.write(d)
        def do_GET(self):
            p = self.path.partition("?")[0]
            if p[:8] == "/Videos/" or p[:7] == "/Audio/":
                asked.append(self.path)
                try: self.answer(data["/Videos/" if p[1] == "V" else "/Audio/"])
                except OSError: self.close_connection = True      # it was not wanted to its end
            else: self.answer(json.dumps({"Items": list(items.values())} if p == "/UserItems/Resume" else items.get(p.rpartition("/")[2], {"Items": []})).encode())
        def do_POST(self): told.append((self.path, json.loads(self.rfile.read(int(self.headers["Content-Length"])) or "{}"))); self.answer(b"")
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Made); threading.Thread(target=srv.serve_forever, daemon=True).start()
    open(os.path.join(DATA, "settings.txt"), "w").write("address=http://127.0.0.1:%d\ntoken=made-up\nuser=u\nname=tester\ndevice=d\nupdate_check=0\n" % srv.server_address[1])

    of = lambda name, n=-1: re.search(name + r"=([^&]*)", asked[n]).group(1)
    dry = lambda: the_log().count("nothing left to play")
    def feed(seconds, kind="/Videos/"): Net.left += int(len(data[kind]) * seconds / 70)
    def run_dry(seconds, kind="/Videos/"):
        n = dry(); feed(seconds, kind); ok = until(lambda: dry() > n, seconds * 1000 + 20000); advance(1500)
        if not ok: check("it runs dry", False, the_log()[-1500:])
    def play(what="Play"):
        Net.left = 2000; n = len(asked); tap_on(what); check("it is asked for", until(lambda: len(asked) > n, 9000), the_log()[-900:])
    def back(): tap(100, 200); tap(40, 100); advance(2000)      # the first touch brings the controls back

    start(4); check("the home page", until(lambda: sees("Slow Film"), 9000), screen()); tap_on("Slow Film"); check("a film's page", until(lambda: sees("Subtitles"), 9000), screen()); advance(400)
    tap_on("Audio"); advance(200); tap_on("Subtitles"); advance(200)
    play(); check("without a setting it is Automatic, and begins at 1.5 Mbps", of("videoBitRate") == "1500000", asked)
    run_dry(5); run_dry(8); check("what runs dry within ten seconds of the start does not count, and once is not enough", len(asked) == 1 and dry() == 2, (len(asked), dry()))
    n = len(Gl.shown); run_dry(8); check("the second time it goes down to 700 kbps", until(lambda: len(asked) == 2, 5000) and of("videoBitRate") == "700000", (asked, the_log()[-900:]))
    seen, at = Gl.shown[-1][1] - Gl.shown[0][1], int(of("startTimeTicks")) / 10000
    check("from the same place: %.1f s, the last picture was at %.1f s" % (at / 1000, seen / 1000), len(Gl.shown) > n and abs(at - seen) < 500)
    check("with the same sound and subtitles", (of("audioStreamIndex"), of("subtitleStreamIndex")) == ("2", "3") == (of("audioStreamIndex", 0), of("subtitleStreamIndex", 0)), asked)
    check("the log says so, and why", re.search(r"ran dry twice within \d+ s: automatic quality goes down to 700 kbps", the_log()), the_log()[-900:])
    feed(8); check("it plays on", until(lambda: len([p for p, _ in told if p == "/Sessions/Playing"]) == 2, 9000), told)
    ends = [(p, b["PlaySessionId"], b["PositionTicks"] / 10000) for p, b in told if not p.endswith("Progress")]
    check("the server is told of the end of the one and the start of the other, at that place", [p for p, *_ in ends] == ["/Sessions/Playing", "/Sessions/Playing/Stopped", "/Sessions/Playing"]
          and [s for _, s, _ in ends] == [of("playSessionId", k) for k in (0, 0, 1)] and all(abs(ms - at) < 500 for _, _, ms in ends[1:]), (ends, at))
    run_dry(6); run_dry(6); run_dry(6); check("there it stays, however often it runs dry", len(asked) == 2, asked)
    feed(8); advance(3000); tap(100, 200); tap(int(10 + 374 + 130), 484); check("also after +30 s", until(lambda: len(asked) == 3, 5000) and of("videoBitRate") == "700000" and int(of("startTimeTicks")) / 10000 > at + 30000, asked)
    feed(5); advance(3000); back()

    play(); check("played anew it begins at 1.5 Mbps again", of("videoBitRate") == "1500000", asked); n = len(asked)
    run_dry(12); feed(5); advance(1000); car_button(PLAY); advance(1000); check("paused", sees("Slow Film") and "[player] paused" in the_log()[-600:], the_log()[-600:]); car_button(PLAY); run_dry(0)
    check("what runs dry within ten seconds of a pause does not count", len(asked) == n, asked)
    feed(13); advance(1000); car_button(PLAY)
    advance(180000); check("a connection that is silent for three minutes of pause is not given up", "connection is lost" not in the_log(), the_log()[-900:])
    car_button(PLAY); run_dry(.05); check("nor do two that are more than three minutes apart", len(asked) == n, (asked, the_log()[-900:]))
    run_dry(8); check("but the next one soon after does", until(lambda: len(asked) == n + 1, 5000) and of("videoBitRate") == "700000", asked); feed(5); advance(3000); back()

    tap(40, 100); advance(600); tap(710, 94); check("the settings show Automatic", until(lambda: sees("Automatic"), 3000), screen())
    tap_on("Video Quality"); advance(200); a = sees("700 kbps"); tap_on("Video Quality"); advance(200); check("then the fixed ones", a and sees("1.5 Mbps"), screen()); tap(40, 100); advance(600)
    tap_on("Slow Film"); until(lambda: sees("Subtitles"), 9000); advance(400); play(); n = len(asked)
    run_dry(12); run_dry(8); run_dry(8); check("a fixed choice stays", len(asked) == n and of("videoBitRate") == "1500000", asked); feed(5); advance(3000); back()
    play(); feed(66); n, k, a = dry(), len(Gl.shown), len(asked); advance(50000); Net.left = NEVER; end = until(lambda: "to the end" in the_log() and Decoder.log[-1][0] == "freed", 90000)
    ahead = max(map(int, re.findall(r"(\d+) kB fetched ahead", the_log()))); check("a good connection fills the buffer: %d kB ahead" % ahead, ahead > 10000)
    times = sorted(int(l.strip(",")) // 90 for l in subprocess.check_output(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "packet=pts", "-of", "csv=p=0", os.path.join(OUT, "film.ts")], text=True).split())
    check("a gap of 45 s that is shorter than that is not noticed", dry() == n and len(asked) == a and "connection is lost" not in the_log(), (dry() - n, asked[a:]))
    got = [ms for _, ms in Gl.shown[k:]]; check("and round its end nothing is lost: %d of %d pictures" % (len(got), len(times)), end and dry() == n and got == times[:len(got)] and len(got) >= len(times) - 3, (end, len(got), got[:3], times[:3]))
    play(); feed(40); n, a, t = dry(), len(asked), now; check("a dead connection: a new one when the buffer has been played", until(lambda: len(asked) > a, 60000) and dry() == n and 38000 < now - t < 48000, (now - t, dry() - n))
    feed(5); a, t = len(asked), now; check("and with little ahead after 25 s without anything", until(lambda: len(asked) > a, 60000) and dry() == n + 1 and 25000 < now - t < 33000, (now - t, dry() - n)); feed(5); advance(3000); back()
    tap(40, 100); advance(600); tap(710, 94); advance(400); tap_on("Video Quality"); advance(200); tap_on("Video Quality"); advance(200); check("round to Automatic again", sees("Automatic"), screen()); tap(40, 100); advance(600)
    play("Slow Song"); n = len(asked)
    run_dry(12, "/Audio/"); run_dry(8, "/Audio/"); run_dry(8, "/Audio/"); check("a song has no steps", len(asked) == n and "/Audio/" in asked[-1], asked)


# ---- against a real Jellyfin ----
def api(method, path, body=None, token=""):
    q = urllib.request.Request(os.environ["JELLY"] + path, method=method, data=json.dumps(body).encode() if body is not None else (b"" if method == "POST" else None), headers={"Content-Type": "application/json",
        "Authorization": 'MediaBrowser Client="Test", Device="Phone", DeviceId="emulator-%s-%s", Version="1"' % (CPU, STORY) + (', Token="%s"' % token if token else "")})
    d = urllib.request.urlopen(q, timeout=20).read(); return json.loads(d) if d else None


def key(ch):
    l = [x for x in letters() if x[0] == ch and x[1] == 1 and x[3] > 560]
    tap(int(l[-1][2]), int(l[-1][3]))


def type_address(text):
    for _ in range(8): tap_on("Delete")
    for ch in text:
        if ch == ":": tap_on("#+="); key(ch); tap_on("#+=")
        else: key(ch)
    advance(600); check("the address is typed on the screen's keys", sees(text), screen()[:200])


def log_in():
    a = api("POST", "/Users/AuthenticateByName", {"Username": os.environ["JELLY_USER"], "Pw": os.environ["JELLY_PASSWORD"]})
    tap_on("Connect", True); check("a code to log in with", until(lambda: sees("enter this code"), 20000), screen()[:300] + the_log()[-900:])
    code = re.search(r"QuickConnectcode(\d{6})", screen()).group(1); api("POST", "/QuickConnect/Authorize?code=" + code, token=a["AccessToken"])
    check("accepted on the phone: the libraries come", until(lambda: sees("Movies") and sees("TV Shows"), 20000), screen()[:300])
    return a["AccessToken"]


def story_server():
    """from the first start to a film, over plain http; tunnels; the login is kept"""
    port = int(os.environ["JELLY"].rpartition(":")[2]); start(4); update_checked(); type_address("http://127.0.0.1:%d" % port)
    check("typing alone goes nowhere", not Net.calls and not Net.permits)
    token = log_in()
    check("leave was asked for names and this port only", Net.permits - {(17, 53)} == {(6, port)}, Net.permits)      # names: the update check may have asked already
    check("and the server registered with the unit's network framework before the first connection", [c[0] for c in Net.calls][:4] == ["register", "control", "socket", "connect"] and Net.calls[0][1] == "http://127.0.0.1:%d/" % port, Net.calls[:4])
    advance(3000); check("posters have come: %d" % (len(Gl.tex) - 1), len(Gl.tex) > 6)
    items = api("GET", "/Items?recursive=true&includeItemTypes=Movie&sortBy=SortName", token=token)["Items"]; film = items[CPU == "A9"]        # each its own: they run at the same time
    tap_on("Seeall"); check("all films", until(lambda: sees("Midnight") and sees("Sista"), 9000), screen()); advance(400)
    tap_on(film["Name"][:5]); check("a film's page", until(lambda: sees("Play") or sees("Resume"), 9000), screen()); advance(400)
    tap_on("Playfrombeginning") if sees("Playfrombeginning") else tap_on("Play")
    check("it plays", until(lambda: len(Gl.shown) > 50, 30000), the_log()[-1500:]); a = Gl.shown[0][1]
    check("at the speed it should: %.2f" % ((Gl.shown[-1][1] - Gl.shown[10][1]) / (Gl.shown[-1][0] - Gl.shown[10][0])), abs((Gl.shown[-1][1] - Gl.shown[10][1]) / (Gl.shown[-1][0] - Gl.shown[10][0]) - 1) < .05)
    advance(4000); Net.cut = True; n = len(Gl.shown); advance(6000); check("a tunnel of six seconds is not noticed", len(Gl.shown) > n + 100, len(Gl.shown) - n); Net.cut = False
    tap(100, 200); tap(int(10 + 374 + 130), 484); n = len(Gl.shown); check("+30 s: it plays on from there", until(lambda: len(Gl.shown) > n + 40, 30000), the_log()[-900:])
    advance(1500); tap(100, 200); at = re.search(r"0:(\d\d)", screen()); check("the clock on the screen agrees", at and 38 <= int(at.group(1)) <= 55, screen())
    tap(40, 100); advance(2500); check("back: the decoder is given back", Decoder.log[-1] == ("freed", 1, 0), Decoder.log[-1])
    seen = api("GET", "/Items/" + film["Id"], token=token)["UserData"]["PlaybackPositionTicks"] / 1e7; check("the server knows how far it was seen: %.0f s" % seen, 35 < seen < 58, seen)
    check("the film's page offers to go on", until(lambda: re.search(r"Resumefrom0:(3[5-9]|[45]\d)", screen()), 9000), screen())
    lost = " 0 left out" in the_log().rpartition("[player] at")[2]; check("no picture was left out", lost, the_log().rpartition("[player] at")[2])
    if CPU == "A15":                                     # one of the two: a film with subtitles, drawn in, or without them where the server's ffmpeg cannot
        tap(40, 100); advance(1500); tap_on("Örnen"); check("a film with subtitles to pick", until(lambda: sees("Subtitles"), 9000), screen()); advance(400)
        tap_on("Subtitles"); advance(300); tap_on("Play"); n = len(Gl.shown); check("it plays with subtitles asked for", until(lambda: len(Gl.shown) > n + 50, 30000), the_log()[-1500:])
        drawn = " subtitles " in subprocess.run(["ffmpeg", "-hide_banner", "-filters"], capture_output=True, text=True).stdout
        check("drawn in by the server, or without them when it cannot", ("without them" in the_log()) != drawn, the_log()[-1500:])
        if not drawn: check("and it says so while it plays", sees("couldnotaddthesubtitles"), screen()); advance(9000); check("for a while", not sees("couldnotaddthesubtitles"), screen())
        tap(100, 200); advance(300); tap(40, 100); advance(2500)      # the first touch brings the controls back
    advance(30000); check("with nothing to fetch the registration is given back", [c for c in Net.calls if c[0] == "control"][-1] == ("control", 1), Net.calls[-3:])
    kept = open(os.path.join(DATA, "settings.txt")).read(); mine = kept.split("token=")[1].split()[0]; check("the login is kept for the next start", len(mine) > 20)
    said = the_log(); check("the log tells the requests, the presses, the film, the speed and the health", all(w in said for w in ("[http] POST /Users/AuthenticateWithQuickConnect: 200", "[http] GET /Videos/#/stream.ts: 200", "[ui] pressed: connect", "[player] play: film, from 0 ms", "kB/s came", "[health] memory 40%", "[settings] server: http, port %d" % port)), said[-3000:])
    check("and is not in the log, nor the server or the user", not [w for w in (mine, "127.0.0.1", os.environ["JELLY_USER"], film["Name"], film["Id"]) if w in the_log()])
    tell_car(Car.hu, 2, 3, 1); advance(300); o = Decoder.log.count(("opened",)); tap_on("Resumefrom"); advance(1500)
    check("driving, a film does not start", Decoder.log.count(("opened",)) == o and sees("parked"), screen()); tap(40, 100); advance(500)
    tap(710, 94); until(lambda: sees("Video Quality"), 5000); scroll_to("Allow video"); check("the settings have video while driving", until(lambda: sees("Allowvideo"), 5000), screen()); tap_on("Allowvideo"); advance(300); tap(40, 100); advance(500)
    n = len(Gl.shown); tap_on("Resumefrom"); check("with it on, it does", until(lambda: len(Gl.shown) > n + 40, 30000), the_log()[-900:])
    check("and the log says so: the setting", "[settings] video while driving is turned on" in the_log(), the_log()[-900:])
    check("and the film that starts", "[player] a film starts while driving" in the_log(), the_log()[-900:])
    tap(100, 200)                                        # the controls go after three seconds, and then the first touch only brings them back
    n = the_log().count("[player] play:"); emit("finger(int,int,int)", 0, 40, 100); emit("finger(int,int,int)", 1, 40, 100); car_button(PREV); advance(2500)
    check("nor does one that comes while it is being closed", the_log().count("[player] play:") == n and Decoder.log[-1][0] == "freed", the_log()[-600:]); tell_car(Car.hu, 2, 0, 0)
    n = the_log().count("[player] play:"); car_button(PLAY); advance(1500); check("a button does not bring back a film that was closed", the_log().count("[player] play:") == n, the_log()[-600:])


def pump(a, b):
    try:
        while True:
            x = a.recv(65536)
            if not x: break
            b.sendall(x)
    except OSError: pass
    for s in (a, b):
        try: s.shutdown(socket.SHUT_RDWR)
        except OSError: pass


def scroll_to(s):
    """down until it is in sight: home grows with what the server has"""
    for _ in range(8):
        if sees(s): break
        emit("finger(int,int,int)", 0, 400, 700); [(advance(16), emit("finger(int,int,int)", 2, 400, 700 - 25 * i)) for i in range(1, 9)]; emit("finger(int,int,int)", 1, 400, 500); advance(1200)


def story_own_server():
    """a real Jellyfin, on a unit without a decoder"""
    start(4); type_address("http://127.0.0.1:" + os.environ["JELLY"].rpartition(":")[2]); token = log_in(); advance(3000)
    film = next(i for i in api("GET", "/Items?recursive=true&includeItemTypes=Movie", token=token)["Items"] if i["Name"].startswith("Nordljus"))      # not one of those that story_server plays
    tap_on("Seeall"); check("all films", until(lambda: sees("Nordljus"), 9000), screen()); advance(400)
    tap_on(film["Name"][:8]); check("its page", until(lambda: sees("Play"), 9000), screen()); advance(400); tap_on("Play")
    check("it plays", until(lambda: len(Gl.shown) > 50, 30000), the_log()[-1500:])
    n = len(Gl.shown); advance(4000); check("24 pictures a second: %d in 4 s" % (len(Gl.shown) - n), 92 <= len(Gl.shown) - n <= 100)
    tap(100, 200); tap(int(10 + 374 + 130), 484); n = len(Gl.shown); check("+30 s: it plays on from there", until(lambda: len(Gl.shown) > n + 40, 30000), the_log()[-900:])
    check("none left out", " 0 left out" in the_log().rpartition("[player] at")[2] and not Decoder.log, the_log().rpartition("[player] at")[2])


def tls_front(names):
    """https in front of the test server, with certificates of an authority of our own; which one is used can be changed"""
    d = os.path.join(OUT, "certificates"); os.makedirs(d); sh = lambda *a: subprocess.run(["openssl", *a], cwd=d, check=True, capture_output=True)
    sh("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "ca.key", "-out", "ca.crt", "-days", "3000", "-subj", "/CN=Test", "-not_before", "20260101000000Z", "-not_after", "20330101000000Z")
    for n, ca in names.items():
        open(d + "/ext", "w").write("subjectAltName=DNS:jelly.test"); sh("req", "-newkey", "rsa:2048", "-nodes", "-keyout", n + ".key", "-out", n + ".csr", "-subj", "/CN=jelly.test")
        sh("x509", "-req", "-in", n + ".csr", "-extfile", "ext", "-out", n + ".crt", *(["-CA", "ca.crt", "-CAkey", "ca.key", "-CAcreateserial"] if ca else ["-signkey", n + ".key"]), "-not_before", "20260101000000Z", "-not_after", "20330101000000Z")
    shutil.copy(d + "/ca.crt", os.path.join(UNIT, "HDD3", "Qt", "0x000000e8", "app", "content", "cacert.pem"))
    listen = socket.socket(); listen.bind(("127.0.0.1", 0)); listen.listen(20); use = [next(iter(names))]; host, port = os.environ["JELLY"].split("//")[1].split(":")

    def one(c):
        try:
            x = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); x.load_cert_chain("%s/%s.crt" % (d, use[0]), "%s/%s.key" % (d, use[0])); c = x.wrap_socket(c, server_side=True); s = socket.create_connection((host, int(port)))
        except OSError: return
        threading.Thread(target=pump, args=(c, s), daemon=True).start(); pump(s, c)

    def accept():
        while True: threading.Thread(target=one, args=(listen.accept()[0],), daemon=True).start()
    threading.Thread(target=accept, daemon=True).start(); Net.https = listen.getsockname()[1]
    return use


def story_tls():
    """https by name, with and without a certificate that is known; music goes on when the app is left and the car drives"""
    use = tls_front({"own": 0, "good": 1}); start(4); type_address("https://jelly.test"); tap_on("Connect", True)
    check("a certificate of nobody known is refused, in words", until(lambda: sees("not trusted"), 20000), screen()[:400] + the_log()[-600:])
    tap_on("Validate"); advance(200); tap_on("Connect", True); check("without the check it is taken", until(lambda: sees("enter this code"), 20000), screen()[:300])
    tap_on("Change Server"); advance(300); tap_on("Validate"); use[0] = "good"; advance(9000); log_in()
    check("port 443 as the unit knows it", ("register", "https://jelly.test:443/") in Net.calls and (6, 443) in Net.permits and "certificate checked" in the_log(), Net.calls[:5])
    print("       the handshake took", re.findall(r"after (\d+) ms, certificate", the_log())[:3], "ms of made-up time")
    scroll_to("Första"); tap_on("Första"); check("an album", until(lambda: sees("Track Ö 2"), 9000), screen()); advance(400); tap_on("Track Ö 2"); w = len(Car.writes)
    check("a song plays, without the video decoder", until(lambda: len(Car.writes) > w + 100, 20000) and not Decoder.log, the_log()[-900:])
    at = lambda: re.findall(r"play: song, from (\d+) ms of \d+, number (\d) of 3", the_log())
    car_button(NEXT); check("the car's next button: the next song", until(lambda: at()[-1] == ("0", "3"), 5000), at()); advance(1500)
    n = len(at()); car_button(NEXT); advance(1000); check("there is none after the last one", len(at()) == n, at())
    car_button(PREV); check("previous, when a song has just begun: the one before", until(lambda: at()[-1] == ("0", "2"), 5000), at()); advance(9000)
    n = len(at()); car_button(PREV); check("and later: the same one from its beginning", until(lambda: len(at()) > n, 5000) and at()[-1] == ("0", "2"), at()); advance(1500)
    sounds = the_log().count("[player] sound:"); w = len(Car.writes); car_button(PLAY); advance(300); w = len(Car.writes); advance(500); a = len(Car.writes) == w; car_button(PLAY); check("play and pause", a and until(lambda: len(Car.writes) > w + 20, 5000), len(Car.writes) - w)
    place(2); w = len(Car.writes); advance(3000); check("the app is left: it goes on", len(Car.writes) > w + 280, len(Car.writes) - w)
    tell_car(Car.hu, 2, 3, 1); w = len(Car.writes); advance(3000); check("the car drives: it goes on", len(Car.writes) > w + 280, len(Car.writes) - w)
    check("the next song comes by itself", until(lambda: the_log().count("[player] sound:") > sounds, 60000), the_log()[-600:]); place(4); advance(300); check("and is on the screen", sees("Track Ö 3"), screen())
    Car.sound_free = False; tell_car(Car.listener, 6, 0); advance(300); w = len(Car.writes); advance(500); check("another source takes the sound: silent", len(Car.writes) == w and sees("another source"), screen())
    Car.sound_free = True; tell_car(Car.listener, 6, 1); advance(1000); check("a song goes on by itself when the sound comes back, even while driving", len(Car.writes) > w + 50 and not sees("another source"), (len(Car.writes) - w, screen()))
    car_button(PLAY); advance(300); w = len(Car.writes); Car.sound_free = False; tell_car(Car.listener, 6, 0); advance(300); Car.sound_free = True; tell_car(Car.listener, 6, 1); advance(1000); check("a song paused by hand stays paused when the sound comes back", len(Car.writes) == w, len(Car.writes) - w)


class Front: port, held, broken, asked = 0, False, False, []         # asked: the requests for the driver display's pictures


def cover_front():
    """in front of the test server: it can hold back or refuse the pictures for the driver display"""
    listen = socket.socket(); listen.bind(("127.0.0.1", 0)); listen.listen(20); Front.port = listen.getsockname()[1]; host, port = os.environ["JELLY"].split("//")[1].split(":")

    def one(c):
        try:
            head = b""
            while b"\r\n\r\n" not in head:
                x = c.recv(65536)
                if not x: c.close(); return
                head += x
            if b"format=Png" in head: Front.asked.append(head.decode())
            while b"format=Png" in head and Front.held: time.sleep(.01)
            if b"format=Png" in head and Front.broken: c.close(); return
            s = socket.create_connection((host, int(port))); s.sendall(head)
        except OSError: return
        threading.Thread(target=pump, args=(c, s), daemon=True).start(); pump(s, c)

    def accept():
        while True: threading.Thread(target=one, args=(listen.accept()[0],), daemon=True).start()
    threading.Thread(target=accept, daemon=True).start()


def story_display():
    """what plays, on the driver display: songs, a film, an episode; a slow server; another source; the setting; the end"""
    cover_front(); start(4); update_checked(); type_address("http://127.0.0.1:%d" % Front.port); token = log_in(); told = Car.display; NOTHING = ["", "", "", ""]
    ids = {i["Name"]: i["Id"] for i in api("GET", "/Items?recursive=true&includeItemTypes=MusicAlbum,Series,Movie", token=token)["Items"]}
    song = lambda letter, n: ["Senstream", *(("Fjordband", "Första Snön") if letter == "Ö" else ("The Test Tones", "Sine of the Times")), "Track %s %d" % (letter, n)]
    since = lambda k, lines, picture=None: [x for x in told[k:] if x.lines == lines and (picture is None or bool(x.picture) == picture)]
    brief = lambda k=0: [x[:4] for x in told[k:]]
    check("nothing is told before something plays", not told and "[dim]" not in the_log(), brief())
    scroll_to("Första"); tap_on("Första"); until(lambda: sees("Track Ö 2"), 9000); advance(400); tap_on("Track Ö 1")
    check("a song: artist, album, title and cover", until(lambda: since(0, song("Ö", 1), True), 30000) and told[-1].size == (200, 200), brief()); advance(9000)
    x = since(0, song("Ö", 1), True); check("it goes twice, three seconds apart, and no more", len(x) == 2 and 2900 < x[1].at - x[0].at < 3500 and {tuple(y.lines) for y in told} == {tuple(song("Ö", 1))}, brief())
    check("the cover is asked for once, with the login", len(Front.asked) == 1 and "/Items/%s/Images/Primary?" % ids["Första Snön"] in Front.asked[0] and "Token=" in Front.asked[0].partition("\r\n")[2] and "Token" not in Front.asked[0].partition("\r\n")[0], len(Front.asked))
    k = len(told); car_button(NEXT); check("the next song", until(lambda: len(told) > k, 5000) and told[k].lines == song("Ö", 2) and told[k].picture == x[0].picture, brief(k))
    Car.sound_free = False; tell_car(Car.listener, 6, 0); k = len(told); advance(9000)
    check("another source has the sound: not even the second time is sent", len(told) == k, brief(k))
    Car.sound_free = True; car_button(PLAY); advance(9000); check("the sound is back: told again, twice", [y.lines for y in told[k:]] == [song("Ö", 2)] * 2 and len(Front.asked) == 1, (brief(k), len(Front.asked)))
    k = len(told); car_button(PLAY); advance(6000); check("a pause changes nothing", len(told) == k, brief(k)); car_button(PLAY); advance(500)

    quiet = lambda: Car.log[-1][0] == "close"
    Car.mode = 6; advance(1500); check("music plays on while the reversing camera is up", not quiet(), Car.log[-1]); Car.mode = 1; advance(1500)
    print("---- the setting"); tap(40, 100); advance(500); tap(40, 100); advance(1200)
    tap(710, 94); until(lambda: sees("Show on driver display"), 5000); k = len(told); tap_on("Show on driver display"); advance(9000)
    check("turned off: cleared, twice", [(y.lines, y.picture) for y in told[k:]] == [(NOTHING, None)] * 2, brief(k))
    k = len(told); tap_on("Show on driver display"); check("turned on: there again, with the cover it already has", until(lambda: len(told) > k, 5000) and told[k].lines[1] == "Fjordband" and told[k].picture == x[0].picture and len(Front.asked) == 1, brief(k))
    tap_on("Pause when backing"); advance(300); Car.mode = 6; advance(1500); check("with All, music waits for the camera too", quiet(), Car.log[-1]); Car.mode = 1; advance(1500); check("and goes on", not quiet(), Car.log[-1]); tap(40, 100); advance(800)

    print("---- a slow server"); scroll_to("Road Trip"); tap_on("Road Trip"); until(lambda: sees("Track Å 1"), 9000); advance(400); k = len(told); tap_on("Track Ö 3"); until(lambda: since(k, song("Ö", 3)), 9000)
    Front.held = True; k = len(told); car_button(NEXT); check("the text does not wait for the cover for long", until(lambda: since(k, song("Å", 1)), 9000) and len(Front.asked) == 2 and not since(k, song("Å", 1), True), (brief(k), len(Front.asked)))
    k = len(told); car_button(NEXT); check("nor does the next song", until(lambda: since(k, song("Ö", 2)), 3000) and told[-1].picture == x[0].picture, brief(k))
    Front.held = False; time.sleep(1); advance(4000); check("a cover that comes too late is not shown", all(y.picture == x[0].picture for y in since(k, song("Ö", 2))) and not since(k, song("Å", 1)), brief(k))
    k = len(told); car_button(PREV)
    if not until(lambda: since(k, song("Å", 1)), 3000): car_button(PREV)      # the song was past its beginning
    check("asked for again it comes: another picture, under another name", until(lambda: since(k, song("Å", 1), True), 30000) and told[-1].picture != x[0].picture and told[-1].name != x[0].name, brief(k))
    check("the pictures do not pile up", [f for f in sorted(os.listdir(DATA)) if f.startswith("cover")] == ["cover0.png", "cover1.png"], os.listdir(DATA))

    print("---- a film, an episode"); tap(40, 100); advance(800); tap(40, 100); advance(1200)
    def to_top():
        for _ in range(8): emit("finger(int,int,int)", 0, 400, 400); [(advance(16), emit("finger(int,int,int)", 2, 400, 400 + 40 * i)) for i in range(1, 9)]; emit("finger(int,int,int)", 1, 400, 720); advance(600)
    to_top(); scroll_to("Första"); tap_on("Första"); until(lambda: sees("Track Ö 2"), 9000); advance(400); Front.broken = True; k, n = len(told), len(Front.asked); tap_on("Track Ö 1")
    check("a cover that does not come: the text alone, and it is asked for once", until(lambda: since(k, song("Ö", 1)), 30000) and not advance(9000) and not since(k, song("Ö", 1), True) and len(Front.asked) == n + 1, (brief(k), len(Front.asked) - n))
    Front.held = True; k, n = len(told), len(Front.asked); car_button(NEXT); until(lambda: len(Front.asked) > n, 9000); car_button(NEXT); until(lambda: since(k, song("Ö", 3)), 9000)
    Front.held = False; time.sleep(1); advance(9000); check("one that fails after the next song began is asked for once more, for that song", len(Front.asked) == n + 2 and since(k, song("Ö", 3)), (brief(k), len(Front.asked) - n))
    Front.broken = False; k = len(told); car_button(PREV)
    if not until(lambda: since(k, song("Ö", 2)), 3000): car_button(PREV)
    check("the next song of the album gets it", until(lambda: since(k, song("Ö", 2), True), 9000), brief(k))
    tap(40, 100); advance(800); tap(40, 100); advance(1200); to_top()
    tap_on("Seeall"); until(lambda: sees("Sista"), 9000); advance(400); tap_on("Sista"); until(lambda: sees("Play"), 9000); advance(400); k = len(told); tap_on("Play")
    film = ["Senstream", "", "", "Sista Färjan (2019)"]; check("a film: its title and poster", until(lambda: since(k, film, True), 30000) and told[-1].size == (133, 200) and ids[film[3]] in Front.asked[-1], brief(k))
    k = len(told); tap(100, 200); advance(300); tap(40, 100); advance(6000); check("closed: cleared, twice", [(y.lines, y.picture) for y in told[k:]][-2:] == [(NOTHING, None)] * 2 and len(since(k, NOTHING)) == 2, brief(k))
    tap(40, 100); advance(800); tap(40, 100); advance(1200); scroll_to("Paper"); tap_on("Paper"); advance(3000)
    if not sees("Play"): tap(150, 520); until(lambda: sees("Play"), 9000); advance(400)
    k = len(told); tap_on("Play"); check("an episode: the series, its own title, and the poster of the series", until(lambda: told[k:] and told[-1].picture, 30000) and told[-1].lines[:3] == ["Senstream", "Paper Planets", ""] and told[-1].lines[3].startswith("Paper Planets S01E0") and told[-1].size == (133, 200) and ids["Paper Planets"] in Front.asked[-1], brief(k))
    said = the_log(); check("no title, server or token in the log", not [w for w in ("Paper", "Sista", "Track", "127.0.0.1", "Token", open(os.path.join(DATA, "settings.txt")).read().split("token=")[1].split()[0]) if w in said])
    print("---- the app closes"); advance(1000); k = len(told); car_button(NEXT); check("another one begins just before", until(lambda: len(told) > k, 9000)); k = len(told); run(gui, 0); advance(590); check("it is cleared before the app is gone", since(k, NOTHING), brief(k))      # main() waits 600 ms


globals()["story_" + STORY]()
place(2); advance(800)
check("nothing was written past the end of a block", not fences(), fences())
low = [(t.name, t.used(), t.reserved) for t in all_threads]
check("stacks: at most %d of %d kB in use on a thread" % max((u // 1024, r // 1024) for _, u, r in low[1:]), all(u < r * .8 for _, u, r in low), low)
log = the_log(); private = [w for w in ("a.ts", "b.ts") if w in log]
check("no name of a film in the log", not private, private)
errors = [l for l in log.splitlines() if "ERROR" in l]
check("no errors in the log but those meant", not errors if STORY in ("film", "plain", "silent", "taken", "handover", "leave", "dry", "backing", "covered", "own", "own_slow", "server", "own_server", "display") else True, errors[:5])
open(os.path.join(OUT, "view.log"), "w").write(log)
sys.exit("%s: %d FAILED" % (STORY, len(fails)) if fails else 0)
