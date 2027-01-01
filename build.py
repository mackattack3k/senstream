#!/usr/bin/env python3
"""Build Senstream for the Sensus head unit.

  python build.py package    build/pkg: the app folder as it sits on the unit
  python build.py car [XX]   the same, then build/car: a VBF for a USB stick; XX = version letters, higher than those of the one that is
                             in the car. Left out: those of the release, which follow from Version in app.conf

Needs Python 3.9 or later and `pip install ziglang` (zig is the compiler, linker and archiver)."""
import glob
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "ihu"))
sys.path.insert(0, os.path.join(HERE, "tools"))
import deps  # noqa: E402
import manifest  # noqa: E402
import toolchain  # noqa: E402

SDK, OUT, SRC, CORE = os.path.join(HERE, "ihu", "openihu"), os.path.join(HERE, "build"), os.path.join(HERE, "src"), os.path.join(HERE, "core")
BR = os.path.join(HERE, "third_party", "bearssl")
BR_FLAGS = "-w -DBR_USE_WIN32_RAND=0 -DBR_USE_WIN32_TIME=0 -DBR_USE_UNIX_TIME=0 -DBR_USE_URANDOM=0 -DBR_USE_GETENTROPY=0 -DBR_LE_UNALIGNED=0 -DBR_BE_UNALIGNED=0".split()
# FFmpeg's H.264 decoder, for a unit without one: of FFmpeg only what is needed for it, and h264/ in place of the rest (all as in Android Auto+)
FF, FF_PORT = os.path.join(HERE, "third_party", "ffmpeg"), os.path.join(HERE, "h264")
FF_FLAGS = ("-w -std=c11 -fno-math-errno -fbuiltin -ffunction-sections -fdata-sections -DHAVE_AV_CONFIG_H -mfpu=neon".split()
            + ["-I", FF_PORT, "-I", os.path.join(FF_PORT, "libc"), "-I", FF])
FF_C = ("cabac golomb h2645_parse h2645_vui h2645data h264_cabac h264_cavlc h264_direct h264_loopfilter h264_mb h264_parse h264_picture h264_ps h264_refs h264_slice "
        "h264chroma h264data h264dec h264dsp h264idct h264pred h264qpel mathtables refstruct startcode vlc videodsp").split()
FF_ARM = ("h264chroma_init_arm.c h264cmc_neon.S h264dsp_init_arm.c h264dsp_neon.S h264idct_neon.S h264pred_init_arm.c h264pred_neon.S h264qpel_init_arm.c "
          "h264qpel_neon.S hpeldsp_neon.S videodsp_armv5te.S videodsp_init_arm.c videodsp_init_armv5te.c").split()
FF_FILES = ([os.path.join(FF, "libavcodec", n + ".c") for n in FF_C] + [os.path.join(FF, "libavutil", n) for n in ("log2_tab.c", "reverse.c")]
            + [os.path.join(FF, "libavcodec", "arm", n) for n in FF_ARM] + [os.path.join(FF_PORT, n) for n in ("h264.c", "arm.S")])
CONF = manifest.read_conf(os.path.join(HERE, "app.conf"))


def program():
    deps.ensure()
    out = os.path.join(OUT, "ihu")
    os.makedirs(out, exist_ok=True)
    tc = toolchain.Ihu(SDK, out)
    tc.imports("coredll", [os.path.join(SDK, "spec", "coredll.spec"), os.path.join(HERE, "ihu", "coredll_auto.spec")])
    tc.cxx_imports("qt", os.path.join(SRC, "qt.imports"))
    # -Wframe-larger-than: the unit hands out a stack page by page, see touch_stack in src/log.c. mp3.c needs more and runs on a thread that has done that
    flags = tc.cflags + ["-ffile-prefix-map=%s=." % HERE, "-I", os.path.join(HERE, "ihu", "libc"), '-DAPP_VERSION="%s"' % CONF["VersionName"], '-DAPP_ID="%s"' % CONF["PackageID"], '-DUPDATE_LIST="%s"' % CONF.get("UpdateList", ""), "-Wall", "-Wextra", "-I", os.path.join(BR, "inc")]
    os.makedirs(os.path.join(out, "br"), exist_ok=True)
    jobs = [(tc.cc + tc.cflags + BR_FLAGS + ["-I", os.path.join(HERE, "ihu", "libc"), "-I", os.path.join(BR, "inc"), "-I", os.path.join(BR, "src")], f, os.path.join(out, "br", os.path.splitext(os.path.basename(f))[0] + ".o"))
            for f in sorted(glob.glob(os.path.join(BR, "src", "**", "*.c"), recursive=True))]
    os.makedirs(os.path.join(out, "ff"), exist_ok=True)
    jobs += [(tc.cc + tc.cflags + FF_FLAGS, f, os.path.join(out, "ff", os.path.splitext(os.path.basename(f))[0] + ".o")) for f in FF_FILES]
    for f in sorted(glob.glob(os.path.join(CORE, "*.c")) + glob.glob(os.path.join(SRC, "*.c*"))):
        big = os.path.basename(f) in ("mp3.c", "art.c")      # other people's code in them
        cmd = tc.cxx + flags + tc.cxxflags if f.endswith(".cpp") else tc.cc + flags
        jobs.append((cmd + (["-w"] if big else ["-Wframe-larger-than=3900"]), f, os.path.join(out, os.path.splitext(os.path.basename(f))[0] + ".o")))

    headers = [h for d in (BR, FF, FF_PORT) for h in glob.glob(os.path.join(d, "**", "*.h"), recursive=True)]
    newest = max(os.path.getmtime(h) for h in headers + [os.path.abspath(__file__), toolchain.__file__, deps.CONFIG])

    def one(j):
        if os.path.basename(os.path.dirname(j[2])) in ("br", "ff") and os.path.exists(j[2]) and os.path.getmtime(j[2]) > max(newest, os.path.getmtime(j[1])): return 0, ""      # does not change
        r = subprocess.run(j[0] + ["-c", "-o", j[2], j[1]], capture_output=True, text=True)
        return r.returncode, r.stderr.strip()
    with ThreadPoolExecutor(min(8, os.cpu_count() or 4)) as pool:
        results = list(pool.map(one, jobs))
    for _, text in results:
        if text: print(text)
    if any(code for code, _ in results): sys.exit("FAILED")
    return tc.link(CONF["ViewProcess"], [j[2] for j in jobs], ["coredll", "qt"])


def package():
    exe, pkg = program(), os.path.join(OUT, "pkg")
    shutil.rmtree(pkg, ignore_errors=True)
    for d in ("qml", "content"): shutil.copytree(os.path.join(HERE, d), os.path.join(pkg, d))
    for f in glob.glob(os.path.join(HERE, "assets", "*.png")) + [exe, os.path.join(HERE, "LICENSE"), os.path.join(HERE, "THIRD-PARTY.md"), os.path.join(FF, "COPYING.LGPLv2.1")]:
        shutil.copy(f, pkg)
    manifest.write_manifest(CONF, os.path.join(pkg, "ManifestFile.ini"))
    print("package folder %s (%d kB)" % (pkg, sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(pkg) for f in fs) // 1024))
    return pkg


def release_letters():                                   # BD for Version 3, BE for 4: what is below BA is for trying things out
    n = 26 + int(CONF["Version"])
    if n >= 26 * 26: sys.exit("no letters are left")
    return chr(65 + n // 26) + chr(65 + n % 26)


def car(letters):
    if not re.fullmatch("[A-Z]{2}", letters): sys.exit("the version letters are two capitals: AA, AB, ...")
    pkg, out, lzss = package(), os.path.join(OUT, "car"), os.path.join(OUT, "lzss")
    subprocess.check_call(toolchain.zig("cc") + ["-O2", "-w", "-o", lzss, os.path.join(HERE, "tools", "lzss.c")])
    shutil.rmtree(out, ignore_errors=True)
    subprocess.check_call([sys.executable, os.path.join(HERE, "tools", "deploy-vbf.py"), "pack", pkg, out, "--lzss", lzss,
                           "--sw-version", letters, "--app-version", CONF["VersionName"]])
    made, = glob.glob(os.path.join(out, "*.vbf"))         # deploy-vbf.py keeps eight letters of the name
    os.rename(made, os.path.join(out, "%s_v%s.vbf" % (CONF["ApplicationName"], CONF["VersionName"])))


if __name__ == "__main__":
    a = sys.argv[1:]
    if a == ["package"]: package()
    elif a[:1] == ["car"] and len(a) < 3: car(a[1] if a[1:] else release_letters())
    else: sys.exit(__doc__)
