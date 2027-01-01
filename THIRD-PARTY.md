# Whose work this is

Senstream is under the GPL 3.0 (`LICENSE`), as it contains parts of Android Auto+.

| Part | By | Licence |
|---|---|---|
| `src/video.c`, `src/sound.c`, `src/log.c`, `src/car.c`, `src/args.h`, `src/firewall.c`, `src/permit*`, `src/qt_min.h`, `src/qt.imports`, `core/util.*`, the picture in `core/draw.c`, `ihu/` but `ihu/openihu/`, `tests/emulate.py`, `tools/deploy-vbf.py`, `tools/lzss.c` | Android Auto+ (aaayd), changed and trimmed | GPL 3.0 |
| `src/shell.cpp`, `src/main.cpp` | after the same parts of Android Auto+ and aaayd's other apps; the HMI sequence follows sls13n's [sensus-sdk](https://github.com/sls13n/sensus-sdk) | here GPL 3.0 |
| `src/camera.c` | after `src/wheel.c` and `src/graph30.c` of Android Auto+ (aaayd) | GPL 3.0 |
| `src/dim.c` | after `view/dim.c` of aaayd's [Plex app](https://github.com/aaayd/SPAppstore-Repo/blob/main/sources/Plex-1.0.0.zip), which has it from Android Auto+ | GPL 3.0 |
| `ihu/openihu/` | [OpenIHU](https://github.com/x119/OpenIHU) (X119) | MIT, see `ihu/openihu/LICENSE` |
| `src/own.*`, `h264/`, `ihu/thread.*`, parts of `src/video.c` | aaayd's Plex app for the Sensus, which has them from Android Auto+ | GPL 3.0 |
| `third_party/ffmpeg/` | the H.264 decoder of [FFmpeg](https://ffmpeg.org) 7.1.6, unmodified files | LGPL 2.1 or later, see `third_party/ffmpeg/COPYING.LGPLv2.1` |
| `third_party/minimp3/` | [minimp3](https://github.com/lieff/minimp3) (lieff), unmodified | CC0 1.0 |
| `third_party/bearssl/` | [BearSSL](https://www.bearssl.org/) (Thomas Pornin), as Android Auto+ has it | MIT, see `third_party/bearssl/LICENSE.txt` |
| `third_party/stb/` | [stb_image](https://github.com/nothings/stb) (Sean Barrett), unmodified | public domain or MIT |
| `content/font.bin` | drawn from [Inter](https://github.com/rsms/inter) (The Inter Project Authors) | SIL Open Font License 1.1, see `content/font-license.txt` |
| `content/cacert.pem` | Mozilla's list of certificate authorities, as [certifi](https://github.com/certifi/python-certifi) has it | MPL 2.0 |

The libraries in `third_party/` are pinned in `third_party.json` and fetched and verified by `tools/deps.py` at build time.

No Volvo file or key is in it. "Jellyfin" is the name of the Jellyfin project. This app is unofficial: the Jellyfin team has not
made, supported or endorsed it, and its icon is its own.
