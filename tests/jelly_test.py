#!/usr/bin/env python3
"""core/http.c, core/json.c and core/jelly.c on this computer, against a real Jellyfin and against certificates that are good, unknown,
too old or for a different address.

    JELLY=http://127.0.0.1:18096 JELLY_USER=tester JELLY_PASSWORD=... .venv/bin/python tests/jelly_test.py

Use a server made for testing: it logs in, plays and logs out. Without JELLY only the parts that need no server are tested."""
import ctypes as C
import http.server
import json
import os
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import urllib.request

import bearssl

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(HERE, "build", "host")
SSL_LIB = bearssl.build(OUT)
LIB = os.path.join(OUT, "libjelly.dylib" if sys.platform == "darwin" else "libjelly.so")
SHARED = ["-dynamiclib"] if sys.platform == "darwin" else ["-shared", "-fPIC"]
subprocess.check_call(["cc", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=undefined", "-fno-sanitize-recover=undefined", '-DAPP_VERSION="test"', *SHARED, "-o", LIB,
                       "-I", os.path.join(HERE, "third_party", "bearssl", "inc")] + [os.path.join(HERE, f) for f in ("core/util.c", "core/json.c", "core/http.c", "core/jelly.c", "tools/host_os.c")] + [SSL_LIB])
lib = C.CDLL(LIB)
TMP = tempfile.mkdtemp()
fails = 0


def check(what, ok, detail=""):
    global fails
    print(("ok    " if ok else "FAIL  ") + what + ("" if ok else "  -> %s" % (detail,)))
    fails += not ok


class Settings(C.Structure):
    _fields_ = [("address", C.c_char * 160), ("token", C.c_char * 80), ("user", C.c_char * 40), ("name", C.c_char * 48), ("device", C.c_char * 40)] + \
               [(k, C.c_int) for k in "check quality sound_lang sub_lang autoplay delay".split()]


class Server(C.Structure): _fields_ = [("tls", C.c_int), ("port", C.c_int), ("check", C.c_int), ("host", C.c_char * 128), ("base", C.c_char * 96)]


class Item(C.Structure):
    _fields_ = [("id", C.c_char * 36), ("art", C.c_char * 36), ("tag", C.c_char * 36), ("wide", C.c_char * 36), ("series", C.c_char * 36), ("name", C.c_char * 100), ("sub", C.c_char * 72)] + \
               [(k, C.c_int) for k in "type playable played number season".split()] + [("length", C.c_uint), ("at", C.c_uint), ("pick_sound", C.c_int), ("pick_subs", C.c_int), ("of", C.c_char * 100), ("lower", C.c_int), ("dry", C.c_uint)]


class Row(C.Structure):
    _fields_ = [("title", C.c_char * 64), ("parent", C.c_char * 36), ("shape", C.c_int), ("count", C.c_int), ("total", C.c_int), ("cap", C.c_int), ("items", C.POINTER(Item)), ("x", C.c_float), ("v", C.c_float)]


class Track(C.Structure): _fields_ = [("index", C.c_int), ("name", C.c_char * 48)]


class Page(C.Structure):
    _fields_ = [(k, C.c_int) for k in "kind fill busy loaded dropped".split()] + [("about", Item), ("text", C.c_char * 900), ("error", C.c_char * 200), ("rows", C.c_int), ("r", Row * 16),
                ("y", C.c_float), ("v", C.c_float), ("more", C.c_int), ("sounds", Track * 8), ("subs", Track * 8)] + [(k, C.c_int) for k in "sound_count sub_count sound_at sub_at".split()]


class JV(C.Structure): _fields_ = [("p", C.c_void_p), ("end", C.c_void_p)]


lib.json.restype = lib.json_key.restype = JV; lib.json.argtypes = [C.c_char_p, C.c_uint]; lib.json_key.argtypes = [JV, C.c_char_p]
lib.json_str.argtypes = [JV, C.c_char_p, C.c_int]; lib.json_next.argtypes = [JV, C.POINTER(JV)]; lib.json_ticks.argtypes = [JV]; lib.json_ticks.restype = C.c_uint
lib.json_int.argtypes = [JV, C.c_int]; lib.http_new.restype = C.c_void_p; lib.http_error.restype = C.c_char_p; lib.http_error.argtypes = [C.c_void_p]
lib.http_all.restype = C.c_void_p
lib.http_all.argtypes = [C.c_void_p, C.POINTER(Server), C.c_char_p, C.c_char_p, C.c_char_p, C.c_char_p, C.c_uint, C.POINTER(C.c_uint), C.POINTER(C.c_int)]
lib.http_ask.argtypes = [C.c_void_p, C.POINTER(Server), C.c_char_p, C.c_char_p, C.c_char_p, C.c_char_p]; lib.http_read.argtypes = [C.c_void_p, C.c_char_p, C.c_uint, C.c_uint]
lib.http_close.argtypes = [C.c_void_p]; lib.page_free.argtypes = [C.POINTER(Page)]
lib.jelly_stream.argtypes = [C.c_void_p, C.POINTER(Item), C.c_uint, C.c_char_p, C.c_char_p, C.c_int]; lib.jelly_next.argtypes = [C.c_void_p, C.POINTER(Item), C.POINTER(Item)]
S = Settings.in_dll(lib, "g_set")
project = os.path.join(TMP, "project"); os.makedirs(project + "/content")
lib.host_folders(project.encode(), TMP.encode())

print("---- JSON")
text = json.dumps({"a": [1, {"Name": "x"}, "}]"], "Name": "Örn \"q\" \\ \u20ac \U0001F600", "n": None, "t": 1234567890000, "deep": {"Name": "no"}, "neg": -5}).encode()
v, buf = lib.json(text, len(text)), C.create_string_buffer(100)
s = lambda j, k, n=100: (lib.json_str(lib.json_key(j, k), buf, n), buf.value.decode())[1]
check("text with escapes and an emoji", s(v, b"Name") == "Örn \"q\" \\ \u20ac \U0001F600", buf.value)
cut = [s(v, b"Name", n) for n in range(6, 40)]
check("cut anywhere it is still UTF-8", all("Örn \"q\" \\ \u20ac \U0001F600".startswith(c) for c in cut), cut)
w = lib.json(b'{"Id":"0123456789abcdef0123456789abcdef"}', 41); check("a 32-letter ID fits in 36 bytes, and in 33", s(w, b"Id", 36) == s(w, b"Id", 33) == "0123456789abcdef" * 2, buf.value)
it, n = JV(), 0
while lib.json_next(lib.json_key(v, b"a"), C.byref(it)): n += 1
check("a list with brackets in its text has 3 parts", n == 3, n)
check("times and numbers", lib.json_ticks(lib.json_key(v, b"t")) == 123456789 and lib.json_int(lib.json_key(v, b"neg"), 0) == -5)
ok = True
for i in range(len(text)):                                # broken off anywhere: nothing may be read past the end (the copy ends right there)
    piece = C.create_string_buffer(text[:i], max(i, 1)); w = lib.json(C.cast(piece, C.c_char_p), i); it = JV(); s(w, b"zz"); a = lib.json_key(w, b"a")
    while lib.json_next(a, C.byref(it)): pass
check("text that is broken off does no harm", ok)

print("---- video quality")
def kept_as(text): open(TMP + "/settings.txt", "w").write(text); lib.settings_load(); os.remove(TMP + "/settings.txt"); return S.quality
check("Automatic when nothing has been chosen", kept_as("") == 3, S.quality)
check("0, 1 and 2 in a settings file are what they were, and 3 is Automatic", [kept_as("quality=%d\r\n" % k) for k in (0, 1, 2, 3)] == [0, 1, 2, 3])
check("a value that is not known changes nothing", kept_as("quality=4\r\n") == 3 and kept_as("quality=-1\r\n") == 3, S.quality)
def asked_for(quality, **k):
    S.quality = quality; p = C.create_string_buffer(1300); lib.jelly_stream(None, C.byref(Item(id=b"x", **k)), 0, b"s", p, 1300)
    q = urllib.parse.parse_qs(p.value.decode().partition("?")[2]); return [q[n][0] for n in ("videoBitRate", "maxWidth", "audioBitRate") if n in q]
got = [asked_for(q, playable=1, lower=l) for q, l in ((0, 0), (1, 0), (2, 0), (3, 0), (3, 1), (2, 1))]
check("the stream's address asks for it: 700 kbps, 1.5 and 3 Mbps; Automatic 1.5 Mbps, or 700 kbps a step down; a fixed one knows no steps",
      [g[:2] for g in got] == [["700000", "480"], ["1500000", "736"], ["3000000", "736"], ["1500000", "736"], ["700000", "480"], ["3000000", "736"]], got)
check("a song is asked for the same whatever it is", [asked_for(q, playable=2, lower=l) for q, l in ((0, 0), (2, 0), (3, 0), (3, 1))] == [["192000"]] * 4); S.quality = 3

print("---- addresses")
def parse(t): x = Server(); return lib.server_parse(C.byref(x), t.encode()) and (x.tls, x.host.decode(), x.port, x.base.decode())
for t, want in (("jf.example.com", (1, "jf.example.com", 443, "")), ("http://10.0.0.5:8096/", (0, "10.0.0.5", 8096, "")), ("HTTPS://a.b/jelly/", (1, "a.b", 443, "/jelly")), ("", 0), ("http://", 0), ("a b", (1, "a", 443, "")), ("a:99999", 0), ("u:p@h", 0), ("https:/a.b", (1, "a.b", 443, "")), ("http:/a.b", 0)):
    check("%r" % t, parse(t) == want, parse(t))

print("---- certificates")
def sh(*a, **k): subprocess.run(a, check=True, capture_output=True, cwd=TMP, **k)
def cert(name, host, ca=None, start=None, end=None, key="rsa:2048"):
    ext = "subjectAltName=DNS:%s" % host
    sh("openssl", "req", "-newkey", *(key.split("|")), "-nodes", "-keyout", name + ".key", "-out", name + ".csr", "-subj", "/CN=" + host)
    open(TMP + "/ext", "w").write(ext)
    days = ["-not_before", start, "-not_after", end] if start else ["-days", "30"]
    sh("openssl", "x509", "-req", "-in", name + ".csr", "-extfile", "ext", "-out", name + ".crt", *(["-CA", "ca.crt", "-CAkey", "ca.key", "-CAcreateserial"] if ca else ["-signkey", name + ".key"]), *days)
sh("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "ca.key", "-out", "ca.crt", "-days", "30", "-subj", "/CN=Test Authority")
shutil.copy(TMP + "/ca.crt", project + "/content/cacert.pem")
cert("good", "localhost", 1); cert("ec", "localhost", 1, key="ec|-pkeyopt|ec_paramgen_curve:P-256"); cert("own", "localhost"); cert("old", "localhost", 1, "20200101000000Z", "20210101000000Z"); cert("other", "else.example", 1)
BODY = bytes(i * 7 & 255 for i in range(300000))
hits, go = [], threading.Event()


class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def do_GET(self):
        hits.append(id(self.connection))
        if self.path == "/chunks":
            self.send_response(200); self.send_header("Transfer-Encoding", "chunked"); self.end_headers()
            for i in range(0, len(BODY), 7001): p = BODY[i:i + 7001]; self.wfile.write(b"%x\r\n" % len(p) + p + b"\r\n")
            self.wfile.write(b"0\r\n\r\n")
        elif self.path[:5] == "/gap/":                    # silent after 7, 10 (the end of a chunk) or 14 bytes, until it may go on
            at, chunks = int(self.path[5:7]), self.path.endswith("chunks"); d = b"5\r\n01234\r\n5\r\n56789\r\n5\r\nabcde\r\n0\r\n\r\n" if chunks else b"0123456789abcde"
            self.send_response(200); self.send_header(*(("Transfer-Encoding", "chunked") if chunks else ("Content-Length", "15"))); self.end_headers()
            cut = {7: 15, 10: 20, 14: 27}[at] if chunks else at; self.wfile.write(d[:cut]); self.wfile.flush(); go.wait(20); self.wfile.write(d[cut:])
        elif self.path == "/cut": self.send_response(200); self.send_header("Content-Length", "1000"); self.end_headers(); self.wfile.write(b"x" * 10); self.wfile.flush(); self.close_connection = True
        else: self.send_response(200); self.send_header("Content-Length", str(len(BODY))); self.end_headers(); self.wfile.write(BODY)


def serve(crt=None):
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    if crt:
        c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); c.load_cert_chain("%s/%s.crt" % (TMP, crt), "%s/%s.key" % (TMP, crt))
        srv.socket = c.wrap_socket(srv.socket, server_side=True)
    srv.handle_error = lambda *a: None
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv.server_address[1]


def get(port, path="/", tls=1, chk=1, h=None):
    h = h or lib.http_new(None); x = Server(tls, port, chk, b"localhost", b""); n, st = C.c_uint(), C.c_int()
    p = lib.http_all(h, C.byref(x), b"GET", path.encode(), b"", None, 1 << 22, C.byref(n), C.byref(st))
    return C.string_at(p, n.value) if p else lib.http_error(h).decode()


ports = {k: serve(k) for k in ("good", "ec", "own", "old", "other")}; plain = serve()
check("a good certificate (RSA)", get(ports["good"]) == BODY, get(ports["good"])[:90]); check("a good certificate (EC)", get(ports["ec"]) == BODY, get(ports["ec"])[:90])
for k, word in (("own", "not trusted"), ("old", "expired"), ("other", "different address")):
    r = get(ports[k]); check("'%s' is refused with the reason" % k, isinstance(r, str) and word in r, r[:90])
    r = get(ports[k], chk=0); check("'%s' is taken without the check" % k, r == BODY, r[:90])
check("in chunks, over TLS and plain", get(ports["good"], "/chunks") == BODY and get(plain, "/chunks", 0) == BODY)
def gap(port, path, tls):
    """what http_read gives while nothing comes, three times, and what has come in the end"""
    go.clear(); h, x, b, d, r = lib.http_new(None), Server(tls, port, 1, b"localhost", b""), C.create_string_buffer(100), b"", 1; lib.http_ask(h, C.byref(x), b"GET", path.encode(), b"", None)
    while r > 0: r = lib.http_read(h, b, 100, 300); d += b.raw[:max(r, 0)]
    silent = [r] + [lib.http_read(h, b, 100, 50) for _ in range(2)]; before, r = d, 1; go.set()
    while r > 0: r = lib.http_read(h, b, 100, 10000); d += b.raw[:max(r, 0)]
    lib.http_close(h); return silent, len(before), d, r
for name, port, tls in (("plain", plain, 0), ("TLS", ports["good"], 1)):
    got = {(at, k): gap(port, "/gap/%02d%s" % (at, k), tls) for at in (7, 10, 14) for k in ("", "chunks")}
    check("a silent connection can be read on, in the middle of a chunk and between two: " + name, all(g == ([-2] * 3, at, b"0123456789abcde", 0) for (at, _), g in got.items()), got)
check("a file that is broken off is no file", isinstance(get(plain, "/cut", 0), str))
check("TLS to a plain server fails in words", "secure" in get(plain))
h = lib.http_new(None); hits.clear(); [get(ports["good"], p, h=h) for p in ("/", "/chunks", "/")]
check("three requests go over one connection", len(set(hits)) == 1 and len(hits) == 3, hits)

if "JELLY" in os.environ:
    B, U, PW = os.environ["JELLY"], os.environ["JELLY_USER"], os.environ["JELLY_PASSWORD"]
    def api(m, p, body=None, token=""):
        r = urllib.request.Request(B + p, method=m, data=json.dumps(body).encode() if body is not None else (b"" if m == "POST" else None), headers={"Content-Type": "application/json",
            "Authorization": 'MediaBrowser Client="Test", Device="Mac", DeviceId="test-phone", Version="1"' + (', Token="%s"' % token if token else "")})
        d = urllib.request.urlopen(r, timeout=20).read(); return json.loads(d) if d else None
    state = lambda: C.c_int.in_dll(lib, "login_state").value
    words = lambda k, n: C.string_at(C.addressof(C.c_char.in_dll(lib, k)), n).split(b"\0")[0].decode()
    def until(f, secs=15):
        t = time.time()
        while not f() and time.time() - t < secs: time.sleep(.05)
        return f()
    print("---- the login")
    lib.settings_load(); device = S.device; S.address = B.encode()
    phone = api("POST", "/Users/AuthenticateByName", {"Username": U, "Pw": PW})["AccessToken"]
    lib.jelly_start(); check("a fresh start is not logged in", state() == 0)
    S.address = b"http://127.0.0.1:%d" % plain; lib.jelly_connect(); check("a server that is not Jellyfin", until(lambda: state() == 4), state())
    S.address = b"http://127.0.0.1:1"; lib.jelly_connect(); until(lambda: state() == 1); check("nobody there", until(lambda: state() == 4) and "reached" in words("login_text", 200), words("login_text", 200))
    S.address = B.encode(); lib.jelly_connect(); until(lambda: state() == 2); first = words("login_code", 12); lib.jelly_connect(); until(lambda: words("login_code", 12) != first and state() == 2)
    code = words("login_code", 12); check("a second try gives a new code", code != first and len(code) == 6, (first, code))
    api("POST", "/QuickConnect/Authorize?code=" + code, token=phone); check("the code is accepted on another device: logged in", until(lambda: state() == 3), state())
    kept = open(TMP + "/settings.txt").read(); check("login and address are kept", S.token.decode() in kept and B in kept and len(S.token) > 20)
    tok, usr = S.token, S.user; C.memset(C.byref(S), 0, C.sizeof(S)); lib.settings_load(); check("a new start has them again", (S.token, S.user, S.device) == (tok, usr, device))
    print("---- the pages")
    def page(fill, about=None):
        p = Page(); p.fill = fill
        if about: p.about = about
        lib.jelly_fill(C.byref(p)); assert until(lambda: not p.busy, 30); return p
    names = lambda r: [r.items[i].name.decode() for i in range(r.count)]
    home = page(0); rows = {home.r[i].title.decode(): home.r[i] for i in range(home.rows)}; print("      ", {k: r.count for k, r in rows.items()})
    check("home has the libraries: films, series, music", home.loaded and [k for k in rows if k in ("Movies", "TV Shows", "Music")] == ["Movies", "TV Shows", "Music"], list(rows))
    check("starred things have rows of their own, after the libraries", list(rows)[-2:] == ["Favorites", "Favorite Music"] and names(rows["Favorites"]) == ["Sista Färjan (2019)"] and names(rows["Favorite Music"]) == ["Sine of the Times"] and rows["Favorite Music"].shape == 1, list(rows))
    check("shapes", (rows["Movies"].shape, rows["Music"].shape) == (0, 1)); check("every one has a picture", all(rows["Movies"].items[i].art for i in range(rows["Movies"].count)))
    lib_ = Item(); lib_.id = rows["Movies"].parent; g = page(1, lib_); check("the whole library", g.r[0].count == 8 == g.r[0].total, (g.r[0].count, g.r[0].total)); print("      ", names(g.r[0]))
    al = page(3, rows["Favorite Music"].items[0]); subs = {al.r[0].items[i].name.decode(): al.r[0].items[i].sub.decode() for i in range(al.r[0].count)}
    check("a song has its own artist, not the album's", subs == {"Track Å 1": "The Test Tones", "Track Å 2": "The Test Tones", "Track Å 3": "Gästen"} and rows["Favorite Music"].items[0].sub.decode() == "The Test Tones", subs)
    film = next(g.r[0].items[i] for i in range(8) if "Blå" in g.r[0].items[i].name.decode()); check("Swedish letters", film.name.decode().startswith("Blå Timmen")); m = page(4, film); check("a film's own page", m.loaded and m.about.length > 50000, m.error)
    series = rows["TV Shows"].items[0]; look = Item(); look.id = series.series or series.id; sp = page(2, look); check("a series has its season with episodes", sp.rows == 1 and sp.r[0].count in (3, 4), (sp.rows, sp.r[0].count)); print("      ", names(sp.r[0]), sp.r[0].items[0].sub.decode())
    al = page(3, rows["Music"].items[0]); check("an album has its 3 songs in order", al.r[0].count == 3 and al.r[0].items[0].playable == 2 and [al.r[0].items[i].number for i in range(3)] == [1, 2, 3], names(al.r[0]))
    check("playlists come after the other libraries, square", list(rows).index("Playlists") > list(rows).index("Music") and rows["Playlists"].shape == 1 and rows["Playlists"].count == 1, list(rows))
    pl_ = page(3, rows["Playlists"].items[0]); check("a playlist has its songs in its own order", names(pl_.r[0]) == ["Track Ö 3", "Track Å 1", "Track Ö 2"], names(pl_.r[0]))
    print("---- streams")
    h = lib.http_new(None); nxt = Item(); eps = sp.r[0]
    check("the next episode", lib.jelly_next(h, C.byref(eps.items[0]), C.byref(nxt)) == 1 and nxt.id == eps.items[1].id); check("none after the last", lib.jelly_next(h, C.byref(eps.items[eps.count - 1]), C.byref(nxt)) == 0)
    auth, path = C.create_string_buffer(400), C.create_string_buffer(1200); lib.jelly_login.argtypes = [C.c_void_p, C.c_char_p, C.c_int]
    def stream(item, frm, name, most=1 << 30):
        assert lib.jelly_stream(h, C.byref(item), frm, name.encode(), path, 1200), lib.http_error(h); x = Server(); lib.jelly_login(C.byref(x), auth, 400); st = lib.http_ask(h, C.byref(x), b"GET", path.value, auth.value, None); b, d = C.create_string_buffer(65536), b""
        while len(d) < most:
            r = lib.http_read(h, b, 65536, 10000)
            if r <= 0: break
            d += b.raw[:r]
        lib.http_close(h); return st, d
    def dur(d, sel): open(TMP + "/s.bin", "wb").write(d); return subprocess.run(["ffprobe", "-v", "error", "-select_streams", sel, "-show_entries", "stream=codec_name,width,height,sample_rate:format=duration", "-of", "json", TMP + "/s.bin"], capture_output=True, text=True).stdout
    st, d = stream(film, 0, "t1"); i = json.loads(dur(d, "v:0")); check("the film comes whole: H.264, 736 wide", st == 200 and i["streams"][0]["codec_name"] == "h264" and i["streams"][0]["width"] == 736 and 55 < float(i["format"]["duration"]) < 70, i); shutil.copy(TMP + "/s.bin", OUT + "/jellyfin-film.ts")
    st, d = stream(film, 40000, "t2"); i = json.loads(dur(d, "v:0")); check("from 40 s on only the rest comes", 15 < float(i["format"]["duration"]) < 25, i["format"])
    st, d = stream(al.r[0].items[0], 0, "t3"); i = json.loads(dur(d, "a:0")); check("a song: MP3 at 48 kHz", i["streams"][0]["codec_name"] == "mp3" and i["streams"][0]["sample_rate"] == "48000", i)
    eagle = next(g.r[0].items[i] for i in range(8) if g.r[0].items[i].name.decode().startswith("Örnens")); ep = page(4, eagle)
    print("      ", [ep.sounds[i].name.decode() for i in range(ep.sound_count)], [ep.subs[i].name.decode() for i in range(ep.sub_count)])
    check("a film with two languages: two sounds and two subtitles, the file's default sound and no subtitles picked", (ep.sound_count, ep.sub_count, ep.sound_at, ep.sub_at) == (2, 2, 1, -1), (ep.sound_count, ep.sub_count, ep.sound_at, ep.sub_at))
    S.sound_lang, S.sub_lang = 1, 2; ep2 = page(4, eagle)       # Swedish sound, English subtitles
    check("the settings' languages are picked at first", (ep2.sound_at, ep2.sub_at) == (0, 1), (ep2.sound_at, ep2.sub_at))
    lib.jelly_stream(h, C.byref(eagle), 0, b"t4", path, 1200); asked = path.value.decode()
    check("and asked for, with nothing picked", "audioStreamIndex=%d&" % ep.sounds[0].index in asked + "&" and "subtitleStreamIndex=%d&" % ep.subs[1].index in asked, asked)
    pick = Item.from_buffer_copy(eagle); pick.pick_sound, pick.pick_subs = ep.sounds[0].index + 1, -1
    lib.jelly_stream(h, C.byref(pick), 0, b"t5", path, 1200); asked = path.value.decode()
    check("a pick wins over the settings, and subtitles can be off", "audioStreamIndex=%d&" % ep.sounds[0].index in asked + "&" and "subtitleStreamIndex" not in asked, asked)
    S.sound_lang = S.sub_lang = 0; pick.pick_sound, pick.pick_subs = ep.sounds[1].index + 1, ep.subs[1].index + 1
    if " subtitles " in subprocess.run(["ffmpeg", "-hide_banner", "-filters"], capture_output=True, text=True).stdout:      # Homebrew's has no libass; Jellyfin's own ffmpeg has
        st, d = stream(pick, 0, "t6", 400000); i = json.loads(dur(d, "v:0")); check("the server plays it so, with the subtitles drawn into the picture", st == 200 and i["streams"][0]["codec_name"] == "h264", (st, i))
    else: print("      not tried: this ffmpeg cannot draw subtitles into the picture")
    print("---- resuming")
    lib.jelly_report.argtypes = [C.c_int, C.POINTER(Item), C.c_char_p, C.c_uint, C.c_int, C.c_int]
    long_ = max((g.r[0].items[i] for i in range(8)), key=lambda x: x.length)
    for w, at in ((0, 0), (1, 30000), (2, 75000)): lib.jelly_report(w, C.byref(long_), b"t9", at, 0, lib.jelly_who())
    time.sleep(1.5); again = page(0); check("a film stopped halfway is under Continue Watching, at its place", again.r[0].title == b"Continue Watching" and any(again.r[0].items[i].id == long_.id and abs(again.r[0].items[i].at - 75000) < 1500 for i in range(again.r[0].count)), [again.r[i].title for i in range(again.rows)])
    lib.jelly_report(2, C.byref(long_), b"t10", 20000, 0, lib.jelly_who() - 1); time.sleep(1.5); again = page(0)
    check("a report made under the login before is not sent", any(again.r[0].items[i].id == long_.id and abs(again.r[0].items[i].at - 75000) < 1500 for i in range(again.r[0].count)))
    print("---- played")
    tunnel = Item.from_buffer_copy(next(g.r[0].items[i] for i in range(8) if g.r[0].items[i].name.startswith(b"The Long Tunnel"))); was = page(4, tunnel).about.played
    tunnel.played = 1; lib.jelly_played(C.byref(tunnel)); time.sleep(1); check("marked played, the server says so too", page(4, tunnel).about.played == 1 and not was)
    tunnel.played = 0; lib.jelly_played(C.byref(tunnel)); time.sleep(1); check("and not played again", page(4, tunnel).about.played == 0)
    print("---- logging out")
    lib.jelly_logout(); check("the login is gone from the disk too", until(lambda: state() == 0) and tok.decode() not in open(TMP + "/settings.txt").read())
    try: api("GET", "/Users/Me", token=tok.decode()); gone = False
    except urllib.error.HTTPError as e: gone = e.code == 401
    check("and from the server", gone); S.address = B.encode(); lib.jelly_password(U.encode(), b"wrong"); check("a wrong password", until(lambda: state() == 4) and "Invalid" in words("login_text", 200)); lib.jelly_password(U.encode(), PW.encode()); check("the right one", until(lambda: state() == 3)); lib.jelly_logout(); until(lambda: state() == 0)
print("---- search playlists")
search_hits = []


class SearchH(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        q = urllib.parse.parse_qs(parsed.query)
        search_hits.append((parsed.path, q))
        term = q.get("searchTerm", [""])[0]
        types = q.get("includeItemTypes", [""])[0]
        if term == "failpl" and types == "Playlist":
            body = b"error"
            self.send_response(500); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
            return
        if types == "Playlist":
            items = [{"Id": "pl-1", "Name": "Road Trip", "Type": "Playlist"}]
            body = json.dumps({"Items": items, "TotalRecordCount": 5}).encode()
        elif term == "full":
            items = [{"Id": "s-%d" % i, "Name": "Track %d" % i, "Type": "Audio", "MediaType": "Audio"} for i in range(100)]
            body = json.dumps({"Items": items, "TotalRecordCount": 150}).encode()
        else:
            items = [{"Id": "m-1", "Name": "Film 1", "Type": "Movie", "MediaType": "Video"}]
            body = json.dumps({"Items": items, "TotalRecordCount": 1}).encode()
        self.send_response(200); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)


search_srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), SearchH)
search_srv.handle_error = lambda *a: None
threading.Thread(target=search_srv.serve_forever, daemon=True).start()
if "JELLY" not in os.environ: lib.jelly_start()
S.address = b"http://127.0.0.1:%d" % search_srv.server_address[1]
S.token = b""
def search_page(term):
    p = Page(); p.fill = 5; p.about.name = term.encode()
    lib.jelly_fill(C.byref(p))
    t = time.time()
    while p.busy and time.time() - t < 15: time.sleep(.02)
    assert not p.busy
    return p
search_hits.clear()
sp_full = search_page("full")
check("search issues separate non-playlist and playlist queries",
      len(search_hits) == 2 and "Playlist" not in search_hits[0][1].get("includeItemTypes", [""])[0]
      and search_hits[0][1].get("limit") == ["100"]
      and search_hits[1][1].get("includeItemTypes") == ["Playlist"]
      and search_hits[1][1].get("limit") == ["100"]
      and search_hits[1][1].get("enableTotalRecordCount") == ["false"], search_hits)
check("a matching playlist is still found when 100 other items match",
      sp_full.loaded == 1 and sp_full.rows == 2 and sp_full.error == b""
      and sp_full.r[0].title == b"Songs" and sp_full.r[0].count == 100 and sp_full.r[0].total == 100
      and sp_full.r[1].title == b"Playlists" and sp_full.r[1].shape == 1 and sp_full.r[1].count == 1 and sp_full.r[1].total == 1
      and sp_full.r[1].parent == b"" and sp_full.r[1].items[0].type == 8 and sp_full.r[1].items[0].id == b"pl-1" and sp_full.r[1].items[0].name == b"Road Trip",
      (sp_full.loaded, sp_full.rows, sp_full.error, sp_full.r[0].count, sp_full.r[1].count))
sp_fail = search_page("failpl")
check("a failed playlist query fails cleanly with no leftover rows",
      sp_fail.loaded == 0 and sp_fail.rows == 0 and b"500" in sp_fail.error, (sp_fail.loaded, sp_fail.rows, sp_fail.error))
search_srv.shutdown()
shutil.rmtree(TMP)
print("%d FAILED" % fails if fails else "all ok"); sys.stdout.flush(); os._exit(1 if fails else 0)
