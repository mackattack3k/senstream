# Senstream, a Jellyfin client

Films, shows and music from your own Jellyfin server, on the full screen of Volvo Sensus head units with software 3.0 and 3.2.
Films play while parked; music plays on while you drive. It is an app of its own and changes nothing in the car's system.

> [!CAUTION]
> **Installing unofficial software can permanently damage your car's head unit.** This software is provided as is, with no warranty. You use it entirely at your own risk, and the authors accept no responsibility for any damage.
>
> **It is for the IHU 3.0 and 3.2.** Each is tried in one car so far.
>
> Apps have full access to the head unit. Only install apps from people you trust.

> [!IMPORTANT]
> **This project is not affiliated with Jellyfin or Volvo in any way.** The Jellyfin team has not made, supported or endorsed it: please do not ask the Jellyfin project for help with it. **No Volvo VBF files or firmware are included or will be provided.**

## Screenshots

From the preview on a Mac (`tools/preview.py`), which runs the same screens as the car.

| Home | A film |
|---|---|
| <img src="docs/screenshots/home.png" width="360" alt="Home with Continue Watching, Next Up and Recently Added"> | <img src="docs/screenshots/film.png" width="360" alt="A film's page with Resume and Mark played"> |
| **Connect to your server** | **Sign in with a Quick Connect code** |
| <img src="docs/screenshots/login.png" width="360" alt="Connect to Server with the on-screen keyboard"> | <img src="docs/screenshots/code.png" width="360" alt="A Quick Connect code to enter in Jellyfin on another device"> |
| **Settings** | |
| <img src="docs/screenshots/settings.png" width="360" alt="Settings: quality, languages, next episode, video delay, driver display"> | |

## How to install

You need a Sensus **IHU 3.0 or 3.2** with [Homebrew](https://github.com/aaayd/SPAppstore) 0.1.16 or later, and a Jellyfin server that the car can reach
over the internet. HTTPS on port 443 works best ([Internet](#internet)).

**Through Homebrew:** in the car, open Homebrew, then **Repositories**, **Discover**, and add Senstream. If it is not listed there, choose
**Add repository** instead and type `mackattack3k/senstream@homebrew`.
Senstream is then on the **Apps** tab: tap **Install**. New releases come as an **Update** there.

**From a USB stick:**

1. Download the `.vbf` of the newest release under [Releases](https://github.com/mackattack3k/senstream/releases) and put it on a USB stick.
2. In the car, open Homebrew, then **Repositories**, **Install from USB**, and pick Senstream.

A newer version installs over the old one the same way.

**Then**, parked: open Senstream, go to full screen, type your server's address and press **Connect**. Log in with Quick Connect or a password.

Something wrong? Keep the stick in while you use the app: its logs land in the stick's `Senstream` folder ([Try it in the car](#try-it-in-the-car)).
Put what happened in an [issue](https://github.com/mackattack3k/senstream/issues).

## What it does

- Rows for Continue Watching, Next Up, Movies, TV, Music and whatever other libraries there are; "See all" opens a library. What you starred in Jellyfin comes last, in Favorites and Favorite Music.
- A film or an episode opens its page first: title, description, Resume and From the start. Nothing plays before you press.
- Its page shows Audio and Subtitles when the film has more than one sound or any subtitles; the languages in the settings are picked at first.
- Mark played on that page, and press again to undo.
- Playing with -10 s, +30 s, a bar to pull, and the next episode by itself. Albums play on when you leave the app or drive.
- A button over a film, in full screen, changes the audio, the subtitles and the video quality while it plays. The film goes on from the same place after a short wait. The quality is changed in the settings too.
- Two quick taps on a film zoom it: a third of the way, then the whole height, then all of the picture again. The sides are cut off for it. The next episode by itself keeps the zoom; a film you open starts without.
- A playlist opens like an album and plays on in its own order. Both have Shuffle.
- Search for films, shows, episodes, albums, artists, songs and playlists, in full screen.
- Login with Quick Connect or a password. It is kept until you log out. Up to four people can stay signed in; the name at the top switches.
- The driver display shows what plays: a song with its artist, album and cover, a film or an episode with its poster. An 8-inch display leaves the pictures out. A setting turns it off.
- A film pauses while the reversing camera is up and then goes on. A setting, "Pause when backing", has All, Video and None. Tried in one car.
- Settings: video quality (Automatic begins at 1.5 Mbps and goes down to 700 kbps when the connection cannot keep up), sound language, subtitles (drawn into the picture by the server), next episode, video delay, Validate certificate.
- Films only play while parked. A setting allows them while driving too; it is marked dangerous, is written to the log, and is off again at every start.
- In the small place on the home screen: a button for the full screen, also over a film, and arrows that move the rows, as the car takes a sideways swipe there for itself.

All of it passes in the emulator against a real Jellyfin 12.4. Live TV and books are left out for now.
What is planned is in the [issues](https://github.com/mackattack3k/senstream/issues).
On an IHU 3.2 it uses the unit's decoder (`libomxr_core.dll`). A 3.0 has none, so there the app's own does it on the processor (FFmpeg's, `src/own.c`).
If that is too slow it leaves out pictures and the sound goes on; a lower video quality in the settings helps.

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

    server or file -> 14 MB ahead -> core/ts.c -+-> src/video.c -> the unit's decoder -> six pictures -> core/draw.c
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

The first build downloads the libraries in `third_party.json` into `third_party/` and checks them, so it needs the internet once.

`tests/server.py` downloads a Jellyfin, fills it with made-up films and throws it away afterwards. It needs a Mac with Apple silicon or
x86_64 or arm64 Linux.

The emulator runs the real ARM program, but the unit around it is made up and work takes no time there. It cannot show whether the unit is
fast enough or whether its decoder takes these streams.

## Changes and releases

Every change is an issue with a pull request linked to it, titled as a conventional commit (`feat: ...`, `fix: ...`). GitHub builds and
tests each one. Pull requests leave the version in `app.conf` alone.

After each merge, a pull request `chore: release X.Y.Z` is opened or updated (`tools/release.py`): `feat` raises the minor number, `fix` and
`perf` the patch. Its checks publish the car file as a release candidate, `vX.Y.Z-rc.N`, to try first. When it is merged, the package that
was tested is published under Releases, with a checksum.

The release is then added to `spappstore.json`, the list that Homebrew reads: at once on the branch `homebrew`, and on `main`, where
Discover looks, by a pull request `chore: Senstream X.Y.Z in the Homebrew list on main`. Merge that one too.

Senstream's page in Homebrew is `pages/0x000000E8`, with the pictures in `docs/screenshots`. The release pull request adds the new version to
its `CHANGELOG.md`, from the titles. To say it in better words, put a `## X.Y.Z` of your own on main before that release: then it is left alone.

## Credits

- [Android Auto+](https://github.com/aaayd/SensusAndroidAutoPlus) by aaayd, where most of what deals with the unit comes from: the video, the sound, the logs, the firewall and the emulator, and its notes on what the unit does
- [Homebrew](https://github.com/aaayd/SPAppstore) by aaayd, which installs it
- [OpenIHU](https://github.com/x119/OpenIHU) by X119 and [sensus-sdk](https://github.com/sls13n/sensus-sdk) by sls13n
- [BearSSL](https://www.bearssl.org/) by Thomas Pornin, [minimp3](https://github.com/lieff/minimp3) by lieff, [stb_image](https://github.com/nothings/stb) by Sean Barrett and the [Inter](https://github.com/rsms/inter) font
- [Jellyfin](https://jellyfin.org), the server it plays from

Everything in full, with licences: [THIRD-PARTY.md](THIRD-PARTY.md). Senstream is under the [GPL 3.0](LICENSE).

Who has helped with Senstream: [CONTRIBUTORS.md](CONTRIBUTORS.md).
