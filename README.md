# MediaCast (native)

One portable Windows exe that casts files from this PC, or links, to a DLNA TV box (Jio Set Top Box).
No installer, Python or browser. Copy `MediaCast.exe` to any writable folder and run it.

The look follows [Xedonium](https://xedonium.com/): its colours, square corners and light and dark themes, redrawn natively.
It starts with the Windows theme; the button at the top right switches it. The colours are the `Theme` table in `src/main.cpp`
and the tokens at the top of `res/remote.html`.

It writes two files beside itself: `mediacast.ini` (settings, resume points) and `mediacast.log`.
Windows asks once to allow network access. Allow it, or the TV cannot fetch files from this PC.
It asks again if the exe moves.

A splash screen covers the window for about a second while the folder opens and the TV is found, at most 2.5 seconds if
the TV is off. Any key or click ends it.

## Several TVs

Click the TV's name (or press T) to see every TV and pick one. Each keeps its own film, queue, volume and
"play the next file" switch, and picking another stops nothing. Resume points are shared, so a film can
continue in another room. A TV that is switched on later appears within a minute, or at once with **Search again**.
Each phone picks its own TV too. The same film in step on two TVs is not possible over DLNA.

## Keys

| Key | Does |
|---|---|
| Space | Play / pause |
| Left / Right | Skip 15 seconds |
| Home | Start from the beginning |
| N | Next in queue or folder |
| + / - / M | Volume / mute |
| Up / Down / Enter / Backspace | Move in the file list / open or cast / folder up |
| Ctrl+V | Paste a path or link |

While a film from MediaCast is playing or paused, the PC's own volume and mute keys control the chosen TV, from any
program and with the window hidden. The PC's volume stays put. Hold Ctrl with them to change the PC instead.
When the film stops they go back to the PC.

Drop files or a folder on the window to cast them, or on "Up next" to queue them.

## Closing to the tray

**X** hides the window and the film keeps playing. MediaCast stays as an icon beside the clock (perhaps under the ^ arrow;
drag it out to keep it in sight).

- Click the icon for a mini player: seek, play, skip, volume. The playback keys above work in it, and Esc closes it.
  With several TVs, click the TV's name in it (or press T) to pick which one it and the taskbar buttons control.
- Right-click it for **Open MediaCast** and **Exit**. Exit is what quits, after asking if a TV is playing from this PC.
- Starting MediaCast again also brings the window back.

Hovering over its taskbar button shows back 15 seconds, play / pause and forward 15 seconds.

## Updates

When a newer version is out, a banner under the TV's name says so. **Download** opens its page in the browser; to update, choose
**Exit** in the tray menu and replace the exe. The **X** hides the banner until the version after that one.

MediaCast asks GitHub for the newest version number shortly after it starts, then once a day. It sends nothing about you or
your files. To turn this off, exit MediaCast and set `check_updates=0` in `mediacast.ini`.

## Phone remote

Click **Phone remote**, switch it on and scan the QR code with the phone's camera. It opens the page and signs in.
Or open the address shown and type the PIN. The QR code contains the PIN, so treat a picture of it like the PIN.
The phone stays signed in until you choose **New PIN**. It is off until you switch it on.

- Only devices with a home-network address are answered (not the internet, not Tailscale).
- A signed-in phone can control playback and see folder and media file names on this PC. It cannot download files.
- After 5 wrong PINs, signing in pauses for a minute, then longer each time.
- The page is plain HTTP, so use it only on Wi-Fi you trust.

## Releases

Finished versions are on the [releases page](https://github.com/ankityadavpurson/mediacast/releases). The version is shown in the
title bar and in the exe's properties. It is written once, in `CMakeLists.txt`, and the release workflow changes it.

Each push to `main` makes a release, numbered from the commit messages since the last one:

| Commit starts with | Version |
|---|---|
| `feat!:` or any `type!:`, or has a `BREAKING CHANGE:` footer | 2.0.0 |
| `feat:` | 1.1.0 |
| `fix:` or anything else | 1.0.1 |
| only `docs:` `chore:` `ci:` `test:` `build:` | no release |

Notes come from "Unreleased" in `CHANGELOG.md`, or from the commits if that is empty. To choose a version, and for the very
first release, run **Release** by hand on the Actions tab.

## Build

Needs Microsoft C++ Build Tools 2022 (C++ workload). Run `build.cmd`; the result is `dist\MediaCast.exe`.

## Code

- `src/dlna` finds the box and sends it commands
- `src/mediaserver` lets each TV, and only that TV, read the file sent to it
- `src/player` controls one TV on its own worker thread: play, queue, resume, polling
- `src/engine` finds the TVs and holds what they share; `src/store` guards the settings
- `src/probe` finds a file's length (Windows Media Foundation, then `ffprobe` if present)
- `src/browser` lists folders in the background; `src/main` is the window
- `src/qr` draws the QR code
- `src/remote` and `res/remote.html` are the phone remote
- `src/update` asks GitHub for the newest version
- `src/cli` is a command-line test tool

## Test without a TV

    python tests\fake_box.py 9100 10
    build\mediacast-cli --box http://127.0.0.1:9100/d.xml cast <file> <file>

`MediaCast.exe --box <url>` (or several, with commas) works the same way and can run beside the real app.
With its phone remote on, check the access rules (this ends with sign-in locked for a minute):

    python tests\remote_test.py 8180 <pin> <full path of a media file>
Never point it at port 8180, which the real app uses. `tests\two_tvs_test.py` does the same for two TVs.
`tests\smoke_test.py` checks that a built exe opens, and `tests\release_test.py` checks the version rules.
`tests\update_test.py` checks the update banner against a pretend GitHub.
`tests\tray_test.py` checks the tray icon, mini player and taskbar buttons.

## Licence

[MIT](LICENSE)
