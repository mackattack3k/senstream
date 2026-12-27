#!/usr/bin/env python3
"""The next release, from the titles merged to main since the last one. Each title is a conventional commit: feat raises the minor
number, fix and perf the patch, a ! after the type the major (the minor while it is 0.x). Other types make no release.

    python tools/release.py [notes.md]      prints name=1.2.3 and number=N (nothing when there is no release yet), writes app.conf
                                            and the notes; for .github/workflows/release-pr.yml"""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(HERE, "ihu"))
import manifest  # noqa: E402

RAISES = {"feat": 1, "fix": 2, "perf": 2}               # 0 the major, 1 the minor, 2 the patch
HEADS = (("Features", ("feat",)), ("Fixes", ("fix", "perf")))


def git(*a): return subprocess.check_output(["git", *a], cwd=HERE, text=True).strip()


def kind(title):
    """(type, breaking) of a conventional title, or None"""
    m = re.match(r"(\w+)(\([^)]*\))?(!)?: \S", title)
    return (m[1], bool(m[3])) if m else None


def next_name(before, titles):
    major, minor, patch = (int(x) for x in before.split("."))
    level = 3
    for t in titles:
        k = kind(t)
        if not k: continue
        if k[1]: level = min(level, 0 if major else 1)
        elif k[0] in RAISES: level = min(level, RAISES[k[0]])
    return (None, "%d.0.0" % (major + 1), "%d.%d.0" % (major, minor + 1), "%d.%d.%d" % (major, minor, patch + 1))[level + 1] if level < 3 else None


def notes(titles):
    out = []
    for head, types in HEADS:
        mine = [t for t in titles if kind(t) and (kind(t)[0] in types or (kind(t)[1] and head == "Features"))]
        if mine: out += ["### " + head, ""] + ["- " + re.sub(r"^\w+(\([^)]*\))?!?: ", "", t) for t in mine] + [""]
    return "\n".join(out)


if __name__ == "__main__":
    if len(sys.argv) > 2: sys.exit(__doc__)
    path = os.path.join(HERE, "app.conf")
    conf = manifest.read_conf(path)
    since = git("log", "-1", "--format=%H", "-G", r"^VersionName", "--", "app.conf")      # the last release, or where the version began
    titles = [t for t in git("log", "--first-parent", "--format=%s", since + "..HEAD").splitlines() if t]
    name = next_name(conf["VersionName"], titles)
    if not name: sys.exit(0)
    number = int(conf["Version"]) + 1
    text = open(path, encoding="utf-8").read()
    text = re.sub(r"(?m)^(VersionName\s*=\s*)\S+", lambda m: m[1] + name, text)
    text = re.sub(r"(?m)^(Version\s*=\s*)\S+", lambda m: m[1] + str(number), text)
    open(path, "w", encoding="utf-8").write(text)
    if len(sys.argv) == 2: open(sys.argv[1], "w", encoding="utf-8").write(notes(titles))
    print("name=%s\nnumber=%d" % (name, number))
