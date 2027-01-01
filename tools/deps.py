"""Download and unpack pinned third-party libraries from third_party.json into third_party/."""
import fcntl
import hashlib
import io
import json
import os
import posixpath
import shutil
import sys
import tarfile
import time
import urllib.request

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(HERE, "third_party.json")
ROOT = os.path.join(HERE, "third_party")


def _stamp(cfg):
    return hashlib.sha256(json.dumps(cfg, sort_keys=True).encode()).hexdigest()


def _matches(rel, patterns):
    for p in patterns:
        if p.endswith("/") and rel.startswith(p):
            return p
        if rel == p:
            return p
    return None


def _fetch(name, cfg):
    dest = os.path.join(ROOT, name)
    stamp_file = os.path.join(dest, ".stamp")
    want_stamp = _stamp(cfg)
    if os.path.exists(stamp_file) and open(stamp_file).read().strip() == want_stamp:
        return

    print("downloading %s (%s)..." % (name, cfg["version"]), flush=True)
    req = urllib.request.Request(cfg["url"], headers={"User-Agent": "senstream-build"})
    for attempt in range(3):
        try:
            with urllib.request.urlopen(req, timeout=120) as r:
                data = r.read()
            break
        except (OSError, urllib.error.URLError):
            if attempt == 2:
                raise
            time.sleep(2 * (attempt + 1))
    got = hashlib.sha256(data).hexdigest()
    if got != cfg["sha256"]:
        sys.exit("%s: sha256 mismatch: expected %s, got %s" % (name, cfg["sha256"], got))

    tmp = os.path.join(ROOT, ".%s.tmp.%d" % (name, os.getpid()))
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp, exist_ok=True)
    seen = set()
    count = 0
    try:
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:*") as tf:
            for m in tf.getmembers():
                if not m.isfile():
                    continue
                norm = posixpath.normpath(m.name)
                if norm.startswith("/") or norm.startswith(".."):
                    continue
                parts = norm.split("/", 1)
                if len(parts) < 2:
                    continue
                rel = parts[1]
                pat = _matches(rel, cfg["files"])
                if not pat:
                    continue
                seen.add(pat)
                out = os.path.join(tmp, *rel.split("/"))
                os.makedirs(os.path.dirname(out), exist_ok=True)
                with tf.extractfile(m) as src, open(out, "wb") as dst:
                    shutil.copyfileobj(src, dst)
                count += 1
        missing = [p for p in cfg["files"] if p not in seen]
        if missing:
            sys.exit("%s: missing in archive: %s" % (name, ", ".join(missing[:5])))
        with open(os.path.join(tmp, ".stamp"), "w") as f:
            f.write(want_stamp + "\n")
        shutil.rmtree(dest, ignore_errors=True)
        os.replace(tmp, dest)
        print("unpacked %s (%d files)" % (name, count), flush=True)
    except BaseException:
        shutil.rmtree(tmp, ignore_errors=True)
        raise


def ensure(*names):
    with open(CONFIG, encoding="utf-8") as f:
        deps = json.load(f)
    wanted = names or tuple(deps)
    os.makedirs(ROOT, exist_ok=True)
    with open(os.path.join(ROOT, ".lock"), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        for name in wanted:
            if name not in deps:
                sys.exit("unknown dependency: " + name)
            _fetch(name, deps[name])


if __name__ == "__main__":
    ensure(*sys.argv[1:])
