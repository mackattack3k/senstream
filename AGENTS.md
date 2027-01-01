# Rules for coding agents

What Senstream is, how it works and how to test it: [README.md](README.md).

## Keep the Homebrew page up to date

People read Senstream's page in Homebrew, in the car. If a change adds or changes something they see, update these in the same pull request:

- `pages/0x000000E8/README.md`, the text of the page
- the pictures in `docs/screenshots`, if a screen in them looks different now. They come from `tools/preview.py`, with the made-up films of `tests/server.py`

Leave `pages/0x000000E8/CHANGELOG.md` alone unless asked to write a `## X.Y.Z` entry by hand. The release pull request fills it in otherwise.

## Titles are conventional commits

Every pull request title is a [conventional commit](https://www.conventionalcommits.org): `type: what it does`. It becomes the commit on main, and the next version number comes from it.

- `feat`, `fix` and `perf` make a release and end up in the changelog that people read in the car
- `docs`, `test`, `ci`, `refactor`, `chore` and other types do not. Use them for what users do not notice
- a `!` after the type (`feat!: ...`) is a breaking change. It makes a release with any type

Write the titles that end up in the changelog for the person in the car. Say what is new for them, not what changed in the code.

- Good: `fix: the sound comes back after another source had it`
- Bad: `fix: reopen waveOut in sound.c`

## Changes

- Make the smallest change that solves the issue. One fix per pull request. Mention other problems you see, but do not fix them there
- Remove code that your change leaves unused. Leave older dead code for a pull request of its own
- Run all tests before you open a pull request. The commands are under [Test](README.md#test) in the README. Say what was not tried in a car: the emulator cannot show if the unit is fast enough
- Never write titles, server addresses, users, passwords or tokens to the log. Other apps in the car can read it
- Do not edit `third_party/`. Code or files from others need a line in `THIRD-PARTY.md`. Never add Volvo files or keys
