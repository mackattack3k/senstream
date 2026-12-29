#!/usr/bin/env python3
"""A Jellyfin made for testing: downloaded, filled with made-up films, series and music, and thrown away afterwards. Macs with Apple
silicon and arm64 Linux only. Needs ffmpeg.

    .venv/bin/python tests/server.py .venv/bin/python tests/run.py      runs the command with JELLY, JELLY_USER and JELLY_PASSWORD set
    .venv/bin/python tests/server.py                                    keeps it running until Ctrl+C, for tools/preview.py

The download and the films stay in build/jellyfin for the next time. It can only be reached from this computer."""
import colorsys
import hashlib
import json
import os
import shutil
import socket
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor

from PIL import Image, ImageDraw, ImageFont

URL, SHA256 = {"darwin": ("https://repo.jellyfin.org/files/server/macos/stable/v12.4/arm64/jellyfin_12.4-arm64.tar.xz", "c107d4e0d85e8ba12924c9114d2a8ad43e9d83540a67923dbef788b93311fe2d"),
               "linux": ("https://repo.jellyfin.org/files/server/linux/stable/v12.4/arm64/jellyfin_12.4-arm64.tar.xz", "df3fb741e5be00810861ea1035bd282f0afff228fcc62812e898e6489676768a")}[sys.platform]
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEEP = os.path.join(HERE, "build", "jellyfin")
MEDIA = os.path.join(KEEP, "media")
USER, PASSWORD = "tester", "made-up-for-testing"
USER2, PASSWORD2 = "passenger", "also-made-up"                 # a second person in the car
MOVIES = ["Nordljus (2021)", "Sista Färjan (2019)", "The Long Tunnel (2023)", "Blå Timmen (2015)", "Midnight Harbor (2024)", "Örnens Dal (2011)",
          "A Very Long Film Title That Does Not Fit Anywhere (2020)", "Rymdvarg (2022)"]
SERIES = [("Kustvakten", 4), ("Paper Planets", 3)]
ALBUMS = [("Fjordband", "Första Snön", "Ö"), ("The Test Tones", "Sine of the Times", "Å")]
ABOUT = "A keeper of a small harbor finds a boat with nobody in it. The light in its cabin is still on. Made up for testing, and long enough for a few lines."


def ffmpeg(*a): subprocess.check_call(["ffmpeg", "-v", "error", "-y", *a])


def program():
    tar, app = os.path.join(KEEP, os.path.basename(URL)), os.path.join(KEEP, "app")
    os.makedirs(KEEP, exist_ok=True)
    if not os.path.exists(tar): urllib.request.urlretrieve(URL, tar + ".part"); os.rename(tar + ".part", tar)
    if hashlib.sha256(open(tar, "rb").read()).hexdigest() != SHA256: os.remove(tar); sys.exit("the download is not the Jellyfin that was expected")
    if not os.path.exists(os.path.join(app, "done")):
        shutil.rmtree(app, ignore_errors=True)
        with tarfile.open(tar) as t: t.extractall(app, filter="tar")
        open(os.path.join(app, "done"), "w").close()
    return next(os.path.join(r, "jellyfin") for r, _, f in os.walk(app) if "jellyfin" in f and "jellyfin.dll" in f)


def picture(path, title, hue, size):
    rgb = lambda h, s, v: tuple(int(255 * c) for c in colorsys.hsv_to_rgb(h % 1, s, v))
    im = Image.new("RGB", size); d = ImageDraw.Draw(im); w, h = size
    for y in range(h): d.line([(0, y), (w, y)], fill=rgb(hue + .12 * y / h, .65, .75 - .5 * y / h))
    d.ellipse((w * .2, h * .12, w * .8, h * .12 + w * .6), fill=rgb(hue + .5, .5, .9))
    d.text((w * .08, h * .66), title, font=ImageFont.load_default(w // 9), fill="white")
    os.makedirs(os.path.dirname(path), exist_ok=True); im.save(path, quality=88)


def film(path, seconds, hue, size="1280x720", tracks=False):
    """tracks: two languages of sound, Swedish first but English the default, and subtitles in both, for picking them"""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tone = lambda f: ["-f", "lavfi", "-i", "aevalsrc='0.3*sin(2*PI*%d*t)*lt(mod(t,1),0.1)':s=48000:d=%d" % (f, seconds)]
    more = []
    if tracks:
        for lang, words in (("swe", "Hej"), ("eng", "Hello")):
            open(path + "." + lang + ".srt", "w").write("".join("%d\n00:00:%02d,000 --> 00:00:%02d,000\n%s %d\n\n" % (k + 1, k * 5, k * 5 + 4, words, k + 1) for k in range(10)))
        more = tone(1500) + ["-i", path + ".swe.srt", "-i", path + ".eng.srt", "-map", "0:v", "-map", "1:a", "-map", "2:a", "-map", "3:s", "-map", "4:s", "-c:s", "srt",
                             "-metadata:s:a:0", "language=swe", "-metadata:s:a:1", "language=eng", "-disposition:a:0", "0", "-disposition:a:1", "default", "-metadata:s:s:0", "language=swe", "-metadata:s:s:1", "language=eng"]
    ffmpeg("-f", "lavfi", "-i", "testsrc2=s=%s:r=24:d=%d,hue=h=%d" % (size, seconds, hue * 360), *tone(500 + hue * 600), *more,
           "-c:v", "libx264", "-preset", "veryfast", "-c:a", "aac", "-shortest", path)
    for lang in ("swe", "eng") if tracks else (): os.remove(path + "." + lang + ".srt")


def song(path, tone, title, artist, album, number):
    ffmpeg("-f", "lavfi", "-i", "sine=f=%d:d=45" % tone, "-metadata", "title=" + title, "-metadata", "artist=" + artist, "-metadata", "album_artist=" + artist, "-metadata", "album=" + album,
           "-metadata", "track=%d" % number, "-c:a", "flac", path)


MEDIA_KIND = "3"                                         # raise it when the films change: what was made before is made again


def media():
    done = os.path.join(MEDIA, "done")
    if os.path.exists(done) and open(done).read() == MEDIA_KIND: return
    shutil.rmtree(MEDIA, ignore_errors=True)
    jobs = []
    for i, m in enumerate(MOVIES):                       # the first one is longer: the tests skip in it
        d = os.path.join(MEDIA, "movies", m); picture(d + "/poster.jpg", m[:-7][:18], i / 8, (600, 900)); picture(d + "/backdrop.jpg", "", i / 8, (1280, 720))
        jobs.append((film, d + "/" + m + ".mkv", 60 if i else 150, i / 8, "1920x800" if i == 2 else "1280x720", m.startswith("\u00d6rnens")))
    for i, (name, count) in enumerate(SERIES):
        d = os.path.join(MEDIA, "tv", name); picture(d + "/poster.jpg", name, .1 + i * .4, (600, 900))
        jobs += [(film, "%s/Season 01/%s S01E%02d.mkv" % (d, name, e), 40, .1 + i * .4 + e * .03) for e in range(1, count + 1)]
    for i, (artist, album, letter) in enumerate(ALBUMS):
        d = os.path.join(MEDIA, "music", artist, album); picture(d + "/cover.jpg", album, .55 + i * .3, (600, 600))
        jobs += [(song, "%s/%02d.flac" % (d, t), 200 + 60 * t + i * 30, "Track %s %d" % (letter, t), artist, album, t) for t in range(1, 4)]
    with ThreadPoolExecutor(4) as pool: list(pool.map(lambda j: j[0](*j[1:]), jobs))
    open(done, "w").write(MEDIA_KIND)


def start(exe, home):
    with socket.socket() as s: s.bind(("127.0.0.1", 0)); port = s.getsockname()[1]
    os.makedirs(home + "/config")
    open(home + "/config/network.xml", "w").write('<?xml version="1.0" encoding="utf-8"?>\n<NetworkConfiguration><InternalHttpPort>%d</InternalHttpPort><PublicHttpPort>%d</PublicHttpPort>'
        "<LocalNetworkAddresses><string>127.0.0.1</string></LocalNetworkAddresses><EnableIPv6>false</EnableIPv6><AutoDiscovery>false</AutoDiscovery></NetworkConfiguration>\n" % (port, port))
    log = open(os.path.join(KEEP, "server.log"), "w")
    return port, subprocess.Popen([exe, "--datadir", home + "/data", "--cachedir", home + "/cache", "--configdir", home + "/config", "--logdir", home + "/log", "--webdir", os.path.join(os.path.dirname(exe), "jellyfin-web"),
                                   "--ffmpeg", shutil.which("ffmpeg")], cwd=os.path.dirname(exe), stdout=log, stderr=log)


def fill(base, server):
    token = ""

    def ask(method, path, body=None):
        q = urllib.request.Request(base + path, method=method, data=json.dumps(body).encode() if body is not None else b"" if method == "POST" else None, headers={"Content-Type": "application/json",
            "Authorization": 'MediaBrowser Client="Setup", Device="Setup", DeviceId="setup", Version="1"' + (', Token="%s"' % token if token else "")})
        d = urllib.request.urlopen(q, timeout=30).read(); return json.loads(d) if d[:1] in (b"{", b"[") else None

    def wait(what, seconds, f):
        for _ in range(seconds * 2):
            if server.poll() is not None: sys.exit("Jellyfin has ended, see build/jellyfin/server.log")
            try:
                if f(): return
            except OSError: pass
            time.sleep(.5)
        sys.exit("Jellyfin: %s takes too long, see build/jellyfin/server.log" % what)
    wait("the start", 120, lambda: ask("GET", "/Startup/Configuration"))
    ask("POST", "/Startup/Configuration", {"UICulture": "en-US", "MetadataCountryCode": "SE", "PreferredMetadataLanguage": "en"})
    ask("GET", "/Startup/User"); ask("POST", "/Startup/User", {"Name": USER, "Password": PASSWORD})
    ask("POST", "/Startup/RemoteAccess", {"EnableRemoteAccess": False}); ask("POST", "/Startup/Complete")
    token = ask("POST", "/Users/AuthenticateByName", {"Username": USER, "Pw": PASSWORD})["AccessToken"]
    ask("POST", "/Users/New", {"Name": USER2, "Password": PASSWORD2})
    c = ask("GET", "/System/Configuration"); c["MinResumeDurationSeconds"] = 30; ask("POST", "/System/Configuration", c)      # it does not remember places in short films otherwise
    kinds = [{"Type": t, "MetadataFetchers": [], "ImageFetchers": []} for t in ("Movie", "Series", "Season", "Episode", "MusicAlbum", "MusicArtist", "Audio")]
    for name, kind, folder in (("Movies", "movies", "movies"), ("TV%20Shows", "tvshows", "tv"), ("Music", "music", "music")):
        ask("POST", "/Library/VirtualFolders?name=%s&collectionType=%s&refreshLibrary=false" % (name, kind), {"LibraryOptions": {"PathInfos": [{"Path": os.path.join(MEDIA, folder)}], "EnableInternetProviders": False, "TypeOptions": kinds}})
    ask("POST", "/Library/Refresh")

    def known():
        n = ask("GET", "/Items/Counts"); return n["MovieCount"] == len(MOVIES) and n["EpisodeCount"] == 7 and n["SongCount"] == 6
    wait("reading the films", 180, known)
    wait("the library scan", 180, lambda: all(t["State"] == "Idle" for t in ask("GET", "/ScheduledTasks") if t["Key"] == "RefreshLibrary"))
    for i in ask("GET", "/Items?recursive=true&includeItemTypes=Movie,Episode")["Items"]:
        if not i["Name"].startswith("Sista"): d = ask("GET", "/Items/" + i["Id"]); d["Overview"] = ABOUT; ask("POST", "/Items/" + i["Id"], d)      # one has none
        if i["Name"].startswith(("Midnight", "Rymdvarg")): ask("POST", "/UserItems/%s/UserData" % i["Id"], {"PlaybackPositionTicks": 20 * 10 ** 7})      # half seen: Continue Watching has a row. Not those that emulate.py plays
        if i["Name"].startswith("Sista"): ask("POST", "/UserFavoriteItems/" + i["Id"])      # starred: Favorites has a row
    songs = {i["Name"]: i["Id"] for i in ask("GET", "/Items?recursive=true&includeItemTypes=Audio")["Items"]}
    d = ask("GET", "/Items/" + songs["Track Å 3"]); d["ArtistItems"] = [{"Name": "Gästen"}]; ask("POST", "/Items/" + d["Id"], d)      # one song on an album is by someone else
    me = ask("GET", "/Users/Me")["Id"]
    ask("POST", "/Playlists", {"Name": "Road Trip", "Ids": [songs[n] for n in ("Track Ö 3", "Track Å 1", "Track Ö 2")], "UserId": me, "MediaType": "Audio"})      # not in album order
    for i in ask("GET", "/Items?recursive=true&includeItemTypes=MusicAlbum")["Items"]:
        if i["Name"] == "Sine of the Times": ask("POST", "/UserFavoriteItems/" + i["Id"])


if __name__ == "__main__":
    if sys.argv[1:2] in (["-h"], ["--help"]): sys.exit(__doc__)
    began = time.time(); exe = program(); media(); home = tempfile.mkdtemp(prefix="jellyfin-"); port, server = start(exe, home); code = 0
    try:
        base = "http://127.0.0.1:%d" % port; fill(base, server)
        print("Jellyfin runs at %s, after %d s. User %s, password %s" % (base, time.time() - began, USER, PASSWORD), flush=True)
        if sys.argv[1:]: code = subprocess.call(sys.argv[1:], env=dict(os.environ, JELLY=base, JELLY_USER=USER, JELLY_PASSWORD=PASSWORD))
        else: server.wait()
    except KeyboardInterrupt: code = 130 if sys.argv[1:] else 0      # the tests did not finish
    finally:
        server.terminate()
        try: server.wait(20)
        except subprocess.TimeoutExpired: server.kill(); server.wait()
        shutil.rmtree(home, ignore_errors=True)
    sys.exit(code)
