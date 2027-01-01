#!/usr/bin/env python3
"""core/ on this computer, against ffmpeg: every picture with its time, and the sound sample by sample.

    .venv/bin/python tests/core_test.py [clip.ts ...]     without a clip: the test clips, made if they are missing"""
import array
import ctypes
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(HERE, "tools"))
import deps  # noqa: E402

deps.ensure("minimp3")
OUT = os.path.join(HERE, "build", "host")
CLIPS = os.path.join(HERE, "build", "clips")
os.makedirs(OUT, exist_ok=True)
LIB = os.path.join(OUT, "libcore.dylib" if sys.platform == "darwin" else "libcore.so")
SHARED = ["-dynamiclib"] if sys.platform == "darwin" else ["-shared", "-fPIC"]
subprocess.check_call(["cc", "-O2", "-Wall", "-Wextra", "-fsanitize=undefined", "-fno-sanitize-recover=undefined", *SHARED, "-o", LIB]
                      + [os.path.join(HERE, "core", f) for f in ("ts.c", "mp3.c", "util.c")])
lib = ctypes.CDLL(LIB)
GOT = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.POINTER(ctypes.c_ubyte), ctypes.c_uint, ctypes.c_uint)
PCM = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.POINTER(ctypes.c_short), ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_uint)
fails = 0


def check(what, ok, detail=""):
    global fails
    print(("ok    " if ok else "FAIL  ") + what + ("" if ok else "  -> %s" % (detail,)))
    fails += not ok


def probe(clip, stream):
    t = subprocess.check_output(["ffprobe", "-v", "error", "-select_streams", stream, "-show_entries", "packet=pts,size", "-of", "csv=p=0", clip], text=True)
    return [tuple(int(v) for v in l.strip(",").split(",")[:2]) for l in t.split()]


def one(clip, step):
    pictures, sizes, pcm, times = [], [], array.array("h"), []

    @GOT
    def got_video(_, p, n, ms):
        w, h = ctypes.c_int(), ctypes.c_int()
        if lib.h264_size(p, n, ctypes.byref(w), ctypes.byref(h)): sizes.append((w.value, h.value))
        pictures.append((ms, n))

    @GOT
    def got_audio(_, p, n, ms): lib.mp3_push(p, n, ms)

    @PCM
    def got_pcm(_, s, frames, channels, rate, ms):
        times.append((ms, len(pcm) // 2, rate, channels)); pcm.frombytes(ctypes.string_at(s, frames * channels * 2))

    state, video, audio = ctypes.create_string_buffer(1024), ctypes.create_string_buffer(1 << 20), ctypes.create_string_buffer(65536)
    lib.ts_start(state, video, audio, got_video, got_audio, None)
    lib.mp3_start(got_pcm, None)
    data = open(clip, "rb").read()
    for i in range(0, len(data), step): lib.ts_push(state, data[i:i + step], len(data[i:i + step]))
    lib.ts_end(state); lib.mp3_end()
    return pictures, sizes, pcm, times


def test(clip):
    print("---- " + os.path.basename(clip))
    pictures, sizes, pcm, times = one(clip, 31960)
    want = probe(clip, "v:0")
    check("%d pictures, each at its time" % len(pictures), [p[0] for p in pictures] == [p[0] // 2 // 45 for p in want], (pictures[:4], want[:4]))
    size = subprocess.check_output(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=width,height", "-of", "csv=p=0", clip], text=True).split()[0]
    check("size %s, told %d times" % (size, len(sizes)), sizes and set(sizes) == {tuple(int(v) for v in size.strip(",").split(","))}, sizes[:3])
    ref = array.array("h", subprocess.check_output(["ffmpeg", "-v", "error", "-flags2", "+skip_manual", "-i", clip, "-map", "0:a:0", "-f", "s16le", "-"]))
    n = min(len(ref), len(pcm))
    check("sound: %d frames, as many as ffmpeg makes" % (len(pcm) // 2), abs(len(ref) - len(pcm)) <= 2304 and n > 0, (len(ref), len(pcm)))
    worst = max(abs(a - b) for a, b in zip(ref[:n], pcm[:n]))
    check("no sample is off by more than %d of 32768" % worst, worst <= 3)
    first = probe(clip, "a:0")[0][0] // 2 // 45
    check("its times run evenly from %d ms" % first, times[0][0] == first and all(abs(ms - first - at * 1000 // rate) <= 2 for ms, at, rate, _ in times), times[:3])
    again = one(clip, 777)
    check("the same in pieces of 777 bytes", again[0] == pictures and again[2] == pcm)


clips = sys.argv[1:]
if not clips:
    clips = [os.path.join(CLIPS, f) for f in ("1-plain.ts", "2-film.ts")]
    if not all(map(os.path.exists, clips)): subprocess.check_call([sys.executable, os.path.join(HERE, "tools", "make-clip.py"), CLIPS])
for c in clips: test(c)
sys.exit("%d FAILED" % fails if fails else 0)
