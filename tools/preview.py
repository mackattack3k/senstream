#!/usr/bin/env python3
"""The app on a Mac: the real QML and all of core/, against a real Jellyfin. The mouse is the finger.

    .venv/bin/python tools/preview.py                      starts from nothing, or with the login of the last time (build/preview-data)
    JELLY=http://127.0.0.1:18096 JELLY_USER=u JELLY_PASSWORD=p .venv/bin/python tools/preview.py --shots <folder>
                                                           goes through the pages by itself, starting from nothing; use a server for testing.
                                                           With --music: series and music; without: setting up, films, settings

Playing is only pretended: a still picture and a clock. Decoder and sound are the unit's. Needs PySide6-Essentials and ffmpeg."""
import ctypes as C
import glob
import json
import os
import subprocess
import sys
import time
import urllib.request

os.environ["QSG_RENDER_LOOP"] = "basic"                  # Python may only be called on the main thread
from PySide6.QtCore import Qt, QTimer, QUrl
from PySide6.QtGui import QGuiApplication
from PySide6.QtQuick import QQuickView, QQuickWindow, QSGRendererInterface

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(HERE, "tools"))
import deps  # noqa: E402

deps.ensure("bearssl", "stb")
OUT = os.path.join(HERE, "build", "host")
CLIP = os.path.join(HERE, "build", "clips", "2-film.ts")
W, H = 736, 416
shots = sys.argv[sys.argv.index("--shots") + 1] if "--shots" in sys.argv else None
MUSIC = "--music" in sys.argv
DATA = os.path.join(HERE, "build", "preview-music" if MUSIC else "preview-shots" if shots else "preview-data")
os.makedirs(OUT, exist_ok=True); os.makedirs(DATA, exist_ok=True)
if shots and os.path.exists(DATA + "/settings.txt"): os.remove(DATA + "/settings.txt")
B = os.path.join(HERE, "third_party", "bearssl")
if not os.path.exists(OUT + "/libbearssl.a"):
    os.makedirs(OUT + "/bearssl", exist_ok=True)
    subprocess.check_call(["cc", "-O2", "-w", "-c", "-I", B + "/inc", "-I", B + "/src"] + glob.glob(B + "/src/**/*.c", recursive=True), cwd=OUT + "/bearssl")
    subprocess.check_call(["ar", "rcs", OUT + "/libbearssl.a"] + glob.glob(OUT + "/bearssl/*.o"))
LIB = OUT + "/libpreview%d.dylib" % os.getpid()
subprocess.check_call(["cc", "-O2", "-g", "-Wall", "-Wextra", "-Wno-unused-function", '-DAPP_VERSION="preview"', "-dynamiclib", "-o", LIB, "-I", B + "/inc"]
                      + [os.path.join(HERE, f) for f in ("core/util.c", "core/json.c", "core/http.c", "core/jelly.c", "core/draw.c", "core/browse.c", "core/art.c", "core/update.c", "tools/host_os.c")] + [OUT + "/libbearssl.a"])
if not os.path.exists(CLIP): subprocess.check_call([sys.executable, os.path.join(HERE, "tools", "make-clip.py"), os.path.dirname(CLIP)])
film = subprocess.check_output(["ffmpeg", "-v", "error", "-ss", "3", "-i", CLIP, "-frames:v", "1", "-pix_fmt", "nv12", "-f", "rawvideo", "-"])
lib, gl = C.CDLL(LIB),  C.CDLL("/System/Library/Frameworks/OpenGL.framework/OpenGL")
os.remove(LIB)
FIND = C.CFUNCTYPE(C.c_void_p, C.c_char_p)
find = FIND(lambda n: C.cast(getattr(gl, n.decode()), C.c_void_p).value if hasattr(gl, n.decode()) else None)
lib.os_ticks.restype = C.c_uint
ticks = lambda: C.c_uint(lib.os_ticks())
luma, pairs = C.create_string_buffer(film[:W * H]), C.create_string_buffer(film[W * H:])


class Item(C.Structure):
    _fields_ = [("id", C.c_char * 36), ("art", C.c_char * 36), ("tag", C.c_char * 36), ("wide", C.c_char * 36), ("series", C.c_char * 36), ("name", C.c_char * 100), ("sub", C.c_char * 72)] + \
               [(k, C.c_int) for k in "type playable played number season".split()] + [("length", C.c_uint), ("at", C.c_uint), ("pick_sound", C.c_int), ("pick_subs", C.c_int), ("of", C.c_char * 100), ("lower", C.c_int), ("dry", C.c_uint)]


class Player(C.Structure): _fields_ = [("show", C.c_int), ("sound_only", C.c_int), ("next", C.c_int), ("at", C.c_uint), ("length", C.c_uint), ("now", Item), ("text", C.c_char_p), ("active", C.c_int)]


NOTHING, TOGGLE, FULL, START, STOP, SEEK, NEXT, CLIP_ = range(8)
queue = (Item * 300).in_dll(lib, "ui_queue")
number = lambda n: C.c_int.in_dll(lib, n).value
p, since = Player(), 0.0


def begin(i, frm):
    global since
    p.now = queue[i]; p.show = 3; p.at = frm; p.length = p.now.length; p.sound_only = p.now.playable == 2; p.next = i + 1 < number("ui_count"); p.i = i; p.text = b""
    QTimer.singleShot(600, lambda: go(2))


def go(show):
    global since
    if p.show: p.show = show; since = time.time() - p.at / 1000


def beat():
    if p.show == 2:
        p.at = int((time.time() - since) * 1000)
        if p.at > p.length: p.show = 0
    lib.ui_playing(C.byref(p))
    if lib.ui_moving(): view.grabWindow() if shots else view.update()      # a window that nobody sees is not drawn otherwise


def finger(kind, x, y):
    global since
    what = lib.ui_touch(kind, int(x), int(y), ticks())
    if what == START: begin(number("ui_at"), C.c_uint.in_dll(lib, "ui_from").value)
    elif what == TOGGLE and p.show: go(1 if p.show == 2 else 2)
    elif what == FULL: place(4)
    elif what == STOP: p.show = 0
    elif what == SEEK: p.at = C.c_uint.in_dll(lib, "ui_from").value; p.show = 3; QTimer.singleShot(400, lambda: go(2))
    elif what == NEXT: begin(p.i + 1, 0)
    elif what == CLIP_: C.memset(C.byref(p.now), 0, C.sizeof(Item)); p.now.name = b"Test clip"; p.show = 2; p.length = 0; p.sound_only = 0
    view.update()


QQuickWindow.setGraphicsApi(QSGRendererInterface.GraphicsApi.OpenGL)
app = QGuiApplication(sys.argv[:1])
view = QQuickView()
view.setTitle("Senstream - preview")
view.setResizeMode(QQuickView.ResizeMode.SizeRootObjectToView)
view.setSource(QUrl.fromLocalFile(os.path.join(HERE, "qml", "main.qml")))
if view.errors(): sys.exit("\n".join(e.toString() for e in view.errors()))
root = view.rootObject()
view.resize(768, 1024)
if shots: view.setPosition(800 if MUSIC else 0, 0)      # side by side: a window that is covered is not drawn
lib.host_folders(HERE.encode(), DATA.encode())
font = open(HERE + "/content/font.bin", "rb").read()
if not lib.draw_load(find) or not lib.draw_font(font, len(font)): sys.exit("an OpenGL function or the font is missing")
lib.settings_load(); lib.jelly_start(); lib.art_start(); lib.ui_start()


def place(state):
    x, y, w, h, top = (8, 320, 748, 576, 499) if state == 3 else (10, 56, 748, 856, 56)
    for k, v in dict(safeX=x, safeY=y, safeWidth=w, safeHeight=h, freeY=top).items(): root.setProperty(k, v)
    lib.ui_place(x, top, w, y + h - top, int(state == 3))
    view.update()


def draw():
    view.beginExternalCommands()
    lib.draw_all(luma if p.show and not p.sound_only else None, pairs, W, H, 1, ticks())
    view.endExternalCommands()
    if C.c_int.in_dll(lib, "draw_broken").value: print("OpenGL refuses something"); os._exit(1)


view.afterRendering.connect(draw, Qt.ConnectionType.DirectConnection)
root.finger.connect(finger)
timer = QTimer(); timer.timeout.connect(beat); timer.start(20)
place(3 if shots else 4); view.show(); view.raise_()


# ---- the tour ----
def api(path, body=None, token=""):
    r = urllib.request.Request(os.environ["JELLY"] + path, method="POST", data=json.dumps(body).encode() if body else b"", headers={"Content-Type": "application/json",
        "Authorization": 'MediaBrowser Client="Phone", Device="Phone", DeviceId="phone", Version="1"' + (', Token="%s"' % token if token else "")})
    d = urllib.request.urlopen(r, timeout=20).read(); return json.loads(d) if d else None
def tap(x, y): finger(0, x, y); QTimer.singleShot(60, lambda: finger(1, x, y))
ROWS = {1: ("1234567890", "qwertyuiopå", "asdfghjklöä", "zxcvbnm.-/"), 2: ("1234567890", "!\"#$%&/()=?", "@+*'^~<>|\\:", "_-;,.{}[]")}
def key(ch, signs=0):
    w = (748 - 16) / 11
    for r, k in enumerate(ROWS[1 + signs]):
        if ch in k: return 10 + (748 - len(k) * w) / 2 + (k.index(ch) + .5) * w, 912 - 5 * 66 - 8 + (r + .5) * 66
def swipe(x0, y0, x1, y1):
    finger(0, x0, y0)
    for i in range(1, 9): time.sleep(.012); finger(2, x0 + (x1 - x0) * i / 8, y0 + (y1 - y0) * i / 8)
    finger(1, x1, y1)
def tour():
    n = [0]
    def shot(name): n[0] += 1; os.makedirs(shots, exist_ok=True); view.grabWindow().scaledToWidth(768, Qt.TransformationMode.SmoothTransformation).save(os.path.join(shots, "%02d-%s.png" % (n[0], name)))
    state = lambda: number("login_state")
    if MUSIC:
        a = api("/Users/AuthenticateByName", {"Username": os.environ["JELLY_USER"], "Pw": os.environ["JELLY_PASSWORD"]})
        open(DATA + "/settings.txt", "w").write("address=%s\ntoken=%s\nuser=%s\nname=tester\n" % (os.environ["JELLY"], a["AccessToken"], a["User"]["Id"]))
        lib.settings_load(); C.c_int.in_dll(lib, "login_state").value = 3; place(4)
        yield 1.5; off = 0 if not resume() else 292
        swipe(400, 800, 400, 420); yield 1.2; swipe(400, 800, 400, 420); yield 1.2; shot("home-end")
        tap(116, 410); yield 1.5; shot("series"); tap(150, 520); yield 1.5; shot("episode"); tap(40, 90); yield .6; tap(40, 90); yield .8
        tap(100, 720); yield 1.2; shot("album"); tap(300, 510); yield 1.2; shot("song"); place(3); yield .4; shot("song-tile"); place(4); yield .3
        tap(624, 692); yield 1; shot("next-song"); tap(40, 90); yield .5; shot("album-playing"); tap(40, 90); yield .6; shot("home-playing")
        tap(100, 360); yield 1.2; shot("continue-watching"); tap(40, 90); yield .6
        tap(650, 94); yield .5; shot("search")
        for ch in "kustvakten": x, y = key(ch); tap(x, y - 84); yield .09      # the music above which the keyboard is
        shot("search-typing"); tap(634, 194); yield 1.5; shot("search-found"); tap(40, 90); yield .6
        tap(580, 94); yield .5; shot("users"); app.quit(); return
    yield .5; shot("tile-first-start"); tap(382, 746); yield .4;
    for _ in range(8): tap(690, 878); yield .09
    signs = 0
    for ch in os.environ["JELLY"]:
        if ch == ":" and not signs: tap(150 + 66, 878); signs = 1; yield .09
        if ch != ":" and signs: tap(150 + 66, 878); signs = 0; yield .09
        tap(*key(ch, signs)); yield .09
    shot("address"); tap(650, 280)
    while state() != 2: yield .1
    yield .3; shot("code"); phone = api("/Users/AuthenticateByName", {"Username": os.environ["JELLY_USER"], "Pw": os.environ["JELLY_PASSWORD"]})["AccessToken"]
    tap(384, 762); yield .5; shot("password"); tap(384, 398)
    while state() != 2: yield .1
    api("/QuickConnect/Authorize?code=" + C.string_at(C.addressof(C.c_char.in_dll(lib, "login_code")), 6).decode(), token=phone)
    while state() != 3: yield .1
    yield 1.5; shot("home"); swipe(600, 650, 250, 650); yield .8; shot("home-row-moved"); swipe(400, 800, 400, 420); yield 1; shot("home-down"); swipe(400, 420, 400, 1000); yield .8
    place(3); yield .6; shot("home-tile"); place(4); yield .4
    yield from find_movies(shot)
    app.quit()
def find_movies(shot):
    # the film that has been begun is in the first row, if there is one; films are in the row after it
    off = 0 if not resume() else 292
    tap(700, 56 + 76 + 6 + 25 + off); yield 1.2; shot("all-films"); swipe(400, 800, 400, 500); yield .8; swipe(400, 500, 400, 900); yield .6
    tap(114, 56 + 76 + 6 + 100); yield 1; shot("film"); tap(294, 370); yield .3; shot("film-loading"); yield 1; shot("film-playing"); yield 3.2; shot("film-alone"); tap(384, 300); yield .3
    finger(0, 300, 868); finger(2, 420, 868); yield .2; shot("film-pulling"); finger(1, 420, 868); yield .8; place(3); yield .4; shot("film-tile"); place(4); yield .3; tap(40, 90); yield .8
    tap(40, 90); yield .5; tap(40, 90); yield .8; off = 0 if not resume() else 292
    swipe(400, 800, 400, 560); yield 2.5; shot("home-again")
    tap(700, 94); yield .5; shot("settings"); tap(600, 258); yield .2; tap(600, 338); yield .2; tap(700, 558); yield .2; shot("settings-changed"); tap(40, 90); yield .5
def resume(): return number_of_rows() > 3
def number_of_rows(): return len(json.loads(urllib.request.urlopen(urllib.request.Request(os.environ["JELLY"] + "/UserItems/Resume?mediaTypes=Video", headers={"Authorization": 'MediaBrowser Client="x", Device="x", DeviceId="x", Version="1", Token="%s"' % open(DATA + "/settings.txt").read().split("token=")[1].split()[0]})).read())["Items"]) * 4


if shots:
    steps = tour()
    def step():
        try: QTimer.singleShot(int(next(steps) * 1000), step)
        except StopIteration: pass
    step(); QTimer.singleShot(60000, lambda: (print("too slow"), app.exit(1)))
r = app.exec(); sys.stdout.flush(); os._exit(r)
