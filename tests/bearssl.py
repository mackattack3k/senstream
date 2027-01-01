"""BearSSL for this computer, built once into build/host/libbearssl.a. Tests that run at the same time wait for each other with a lock."""
import fcntl
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(HERE, "tools"))
import deps  # noqa: E402


def build(out):
    deps.ensure("bearssl")
    lib = os.path.join(out, "libbearssl.a")
    os.makedirs(out, exist_ok=True)
    with open(lib + ".lock", "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if not os.path.exists(lib):
            o, b = os.path.join(out, "bearssl"), os.path.join(HERE, "third_party", "bearssl")
            os.makedirs(o, exist_ok=True)
            subprocess.check_call(["cc", "-O2", "-w", "-fPIC", "-c", "-I", b + "/inc", "-I", b + "/src"] + glob.glob(b + "/src/**/*.c", recursive=True), cwd=o)
            subprocess.check_call(["ar", "rcs", lib + ".part"] + glob.glob(o + "/*.o"))
            os.replace(lib + ".part", lib)
    return lib
