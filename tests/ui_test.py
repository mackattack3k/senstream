#!/usr/bin/env python3
"""The screens, without a screen (ui_test.c): one story and four monkeys at the same time, with checks for memory errors.

    JELLY=http://127.0.0.1:18096 JELLY_USER=tester JELLY_PASSWORD=... .venv/bin/python tests/ui_test.py      a server made for testing"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.request
from concurrent.futures import ThreadPoolExecutor

import bearssl
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))
import deps  # noqa: E402

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(HERE, "build", "host")
deps.ensure("stb")
bearssl.build(OUT)
T = tempfile.mkdtemp()
subprocess.check_call(["cc", "-O1", "-g", "-Wall", "-Wno-unused-function", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", '-DAPP_VERSION="test"', "-I", HERE + "/third_party/bearssl/inc", "-o", T + "/ui",
                       HERE + "/tests/ui_test.c"] + [HERE + "/" + f for f in ("core/util.c", "core/json.c", "core/http.c", "core/jelly.c", "core/draw.c", "core/art.c", "core/update.c", "tools/host_os.c")] + [OUT + "/libbearssl.a"])
J, U, P = (os.environ[k] for k in ("JELLY", "JELLY_USER", "JELLY_PASSWORD"))


def one(job):
    d = os.path.join(T, "-".join(job)); os.makedirs(d)
    if job[0] == "monkey":                                # logged in already
        r = urllib.request.Request(J + "/Users/AuthenticateByName", data=json.dumps({"Username": U, "Pw": P}).encode(), headers={"Content-Type": "application/json",
            "Authorization": 'MediaBrowser Client="Test", Device="Mac", DeviceId="monkey%s", Version="1"' % job[1]})
        a = json.load(urllib.request.urlopen(r))
        open(d + "/settings.txt", "w").write("address=%s\ntoken=%s\nuser=%s\nname=%s\ndevice=monkey%s\n" % (J, a["AccessToken"], a["User"]["Id"], U, job[1]))
    try: r = subprocess.run([T + "/ui", *job], env=dict(os.environ, PROJECT=HERE, DATA=d), capture_output=True, text=True, timeout=100)
    except subprocess.TimeoutExpired as e: return 1, "FAIL  it hangs\n" + (e.stdout or b"").decode()
    return r.returncode, r.stdout + ("" if not r.returncode else r.stderr[-3500:])


with ThreadPoolExecutor(5) as pool: results = list(pool.map(one, [("story",), ("monkey", "1"), ("monkey", "2"), ("monkey", "3"), ("monkey", "4")]))
for code, text in results: print(text)
shutil.rmtree(T)
sys.exit(any(c for c, _ in results))
