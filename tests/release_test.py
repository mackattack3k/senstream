#!/usr/bin/env python3
"""tools/release.py: which version the titles merged since the last release give, and the notes of the release pull request.

    .venv/bin/python tests/release_test.py"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))
import release  # noqa: E402

fails = 0


def check(what, ok, detail=""):
    global fails
    print(("ok    " if ok else "FAIL  ") + what + ("" if ok else "  -> %s" % (detail,)))
    fails += not ok


for before, titles, want in (
        ("0.2.0", ["fix: a (#1)"], "0.2.1"),
        ("0.2.0", ["fix: a (#1)", "feat: b (#2)", "docs: c (#3)"], "0.3.0"),
        ("0.2.3", ["perf: a"], "0.2.4"),
        ("0.2.0", ["feat!: a"], "0.3.0"),                # while 0.x a break raises the minor
        ("1.4.2", ["feat(ui)!: a", "fix: b"], "2.0.0"),
        ("1.4.2", ["feat(ui): a"], "1.5.0"),
        ("0.2.0", ["docs: a", "chore: b", "ci: c"], None),
        ("0.2.0", ["Rename things", "feat:missing space"], None),      # not conventional: no release
        ("0.2.0", [], None)):
    got = release.next_name(before, titles)
    check("%s with %s gives %s" % (before, titles, want), got == want, got)

n = release.notes(["feat: search (#9)", "fix(ui): the keyboard (#27)", "docs: words", "feat!: a break (#30)", "perf: faster (#31)"])
check("notes list features, then fixes, without their types", n.split("\n") == [
    "### Features", "", "- search (#9)", "- a break (#30)", "", "### Fixes", "", "- the keyboard (#27)", "- faster (#31)", ""], n)
check("no notes without a feature or fix", release.notes(["docs: a", "chore: b"]) == "")

sys.exit(1 if fails else 0)
