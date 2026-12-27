# Senstream, a Jellyfin client

A Jellyfin player for the Volvo Sensus head unit **IHU 3.2** (Windows CE 7, ARM), installed through aaayd's Homebrew. For use while parked.

**This is an unofficial app.** It is not made, supported or endorsed by the Jellyfin team or by Volvo. Please do not ask the Jellyfin project
for help with it.

## What it does

- Rows for Continue Watching, Next Up, Movies, TV, Music and whatever other libraries there are; "See all" opens a library. What you starred in Jellyfin comes last, in Favorites and Favorite Music.
- A film or an episode opens its page first: title, description, Resume and From the start. Nothing plays before you press.
- Its page shows Audio and Subtitles when the film has more than one sound or any subtitles; the languages in the settings are picked at first.
- Mark played on that page, and press again to undo.
- Playing with -10 s, +30 s, a bar to pull, and the next episode by itself. Albums play on when you leave the app or drive.
- A playlist opens like an album and plays on in its own order. Both have Shuffle.
- Search for films, shows, episodes, albums, artists and songs, in full screen.
- Login with Quick Connect or a password. It is kept until you log out. Up to four people can stay signed in; the name at the top switches.
- Settings: video quality, sound language, subtitles (drawn into the picture by the server), next episode, video delay, Validate certificate.
- Films only play while parked. A setting allows them while driving too; it is marked dangerous, is written to the log, and is off again at every start.
- A button for the full screen in the small place on the home screen, both while browsing and over a film.

All of it passes in the emulator against a real Jellyfin 12.4. **None of it has run in a car yet.** Live TV and books are left out.
What is planned is in the [issues](https://github.com/mackattack3k/senstream/issues).
It has only the decoder of the 3.2 (`libomxr_core.dll`). A 3.0 would play the sound without a picture.

## Internet

The car lets no app online by itself. When you press Connect, the app adds a firewall rule for names and for your server's port, and
registers the server with the unit's network framework. The rules are gone when the app ends. HTTPS on port 443 is the way that is known to work
from apps in a car (Android Auto+, Homebrew). Other ports and plain HTTP go the same way, but whether the car lets them through is not known.

With "Validate certificate" off, any certificate is taken: use that only for a server with a certificate of its own. The login is stored in
`settings.txt` in the app's data folder, where other apps on the unit can read it. Log out before you give the car away.

## Try it in the car

1. `.venv/bin/python build.py car AB` makes `build/car`. Each build needs higher letters than the last one installed. Releases begin at BA.
2. Put the VBF on a USB stick and install it with Homebrew: Repositories, Install from USB.
3. `.venv/bin/python tools/make-clip.py /Volumes/<stick>/Senstream` puts two test clips on a stick. Each has a flash and a beep every second.
   Add a film of your own with `tools/make-clip.py <folder> <film> [seconds]`.
4. Parked, open Senstream, go to full screen and press "Test clip from USB". Each press plays the next clip. This needs no internet.
   After the login the same button is in the settings.
5. Leave the stick in for ten seconds afterwards. The logs are then in its `Senstream` folder, as `view-NNNN.log`, one for each run.
   They tell what was pressed, each request with its answer and time, the settings, how playing goes every ten seconds, and memory and frames
   once a minute. No title, server, user, password or token is in them.

The unit's video decoder is shared with the car's own programs, and a unit has restarted before while an app used it (Android Auto+'s
notes). So the app leaves a marker while it opens the decoder. If the unit restarts there, the app leaves the decoder alone until you
press play again.

## How it works

    server or file -> 4 MB ahead -> core/ts.c -+-> src/video.c -> the unit's decoder -> six pictures -> core/draw.c
                                               +-> core/mp3.c  -> src/sound.c -> waveOut
                                                                      '-- the clock: which picture is due

`core/` is plain C and also runs on a Mac: `browse.c` (all screens and touches), `jelly.c` (login, pages, streams), `http.c` (with BearSSL),
`art.c` (posters), `draw.c` (OpenGL). `src/` deals with the unit. `src/shell.cpp` and `qml/main.qml` are the thin Qt part that the unit needs:
a window and the touches. The letters are drawn beforehand by `tools/make-font.py`.

## Test

    python3 -m venv .venv && .venv/bin/pip install -r requirements.txt      once; also needs cc and ar, ffmpeg and OpenSSL 3.5 or newer
    .venv/bin/python build.py package
    .venv/bin/python tests/server.py .venv/bin/python tests/run.py          all tests
    .venv/bin/python tests/run.py                                           only those that need no Jellyfin
    .venv/bin/python tests/server.py .venv/bin/python tools/preview.py      the screens on a Mac; also needs PySide6

`tests/server.py` downloads a Jellyfin, fills it with made-up films and throws it away afterwards. It needs a Mac with Apple silicon or
arm64 Linux.

The emulator runs the real ARM program, but the unit around it is made up and work takes no time there. It cannot show whether the unit is
fast enough or whether its decoder takes these streams.

## Changes and releases

Every change is an issue with a pull request linked to it, titled as a conventional commit (`feat: ...`, `fix: ...`). GitHub builds and
tests each one. Pull requests leave the version in `app.conf` alone.

After each merge, a pull request `chore: release X.Y.Z` is opened or updated (`tools/release.py`): `feat` raises the minor number, `fix` and
`perf` the patch. Its checks publish the car file as a release candidate, `vX.Y.Z-rc.N`, to try first. When it is merged, the package that
was tested is published under Releases, with a checksum.
