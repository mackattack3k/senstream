#!/usr/bin/env python3
"""All tests, several at a time: core/ against ffmpeg, and the program for the unit in the emulator on both processors. With JELLY,
JELLY_USER and JELLY_PASSWORD in the environment (a server made for testing) also everything that needs a Jellyfin.

    .venv/bin/python build.py package && .venv/bin/python tests/run.py"""
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
jobs = [("core", None), ("assets", None), ("release", None)] + ([("jelly", None), ("ui", None)] if "JELLY" in os.environ else []) + [(s, c) for s in ("film", "plain", "silent", "taken", "broken", "leave", "dry", "backing", "covered") + (("server", "tls", "display") if "JELLY" in os.environ else ()) for c in ("A15", "A9")]


def one(j):
    cmd = [sys.executable, os.path.join(HERE, j[0] + "_test.py")] if j[1] is None else [sys.executable, os.path.join(HERE, "emulate.py"), j[0]]
    return subprocess.run(cmd, env=dict(os.environ, CPU=j[1] or ""), capture_output=True, text=True)


with ThreadPoolExecutor(max(2, (os.cpu_count() or 4) // 2)) as pool: results = list(pool.map(one, jobs))
bad = 0
for (name, cpu), r in zip(jobs, results):
    ok = r.stdout.count("ok    ")
    print("%-7s %-4s %s, %d checks passed" % (name, cpu or "", "FAILED" if r.returncode else "ok", ok))
    if r.returncode: bad += 1; print("\n".join(l for l in r.stdout.splitlines() if not l.startswith("ok")) + "\n" + r.stderr[-1500:])
sys.exit("%d FAILED" % bad if bad else 0)
