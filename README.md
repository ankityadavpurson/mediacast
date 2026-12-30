# MediaCast (native)

One portable Windows exe that casts files from this PC, or links, to a DLNA TV box (Jio Set Top Box).
No installer, Python or browser. Copy `MediaCast.exe` to any writable folder and run it.

The look follows [Xedonium](https://xedonium.com/): its colours, square corners and light and dark themes, redrawn natively.
It starts with the Windows theme; the button at the top right switches it. The colours are the `Theme` table in `src/main.cpp`
and the tokens at the top of `res/remote.html`.

It writes two files beside itself: `mediacast.ini` (settings, resume points) and `mediacast.log`.
Windows asks once to allow network access. Allow it, or the TV cannot fetch files from this PC.
It asks again if the exe moves.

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

Drop files or a folder on the window to cast them, or on "Up next" to queue them.

## Phone remote

Click **Phone remote**, switch it on and scan the QR code with the phone's camera. It opens the page and signs in.
Or open the address shown and type the PIN. The QR code contains the PIN, so treat a picture of it like the PIN.
The phone stays signed in until you choose **New PIN**. It is off until you switch it on.

- Only devices with a home-network address are answered (not the internet, not Tailscale).
- A signed-in phone can control playback and see folder and media file names on this PC. It cannot download files.
- After 5 wrong PINs, signing in pauses for a minute, then longer each time.
- The page is plain HTTP, so use it only on Wi-Fi you trust.

## Build

Needs Microsoft C++ Build Tools 2022 (C++ workload). Run `build.cmd`; the result is `dist\MediaCast.exe`.

## Code

- `src/dlna` finds the box and sends it commands
- `src/mediaserver` lets the box, and only the box, read the file being cast
- `src/engine` is the worker thread: queue, resume, polling
- `src/probe` finds a file's length (Windows Media Foundation, then `ffprobe` if present)
- `src/browser` lists folders in the background; `src/main` is the window
- `src/qr` draws the QR code
- `src/remote` and `res/remote.html` are the phone remote
- `src/cli` is a command-line test tool

## Test without a TV

    python tests\fake_box.py 9100 10
    build\mediacast-cli --box http://127.0.0.1:9100/d.xml cast <file> <file>

`MediaCast.exe --box <url>` works the same way and can run beside the real app.
With its phone remote on, check the access rules (this ends with sign-in locked for a minute):

    python tests\remote_test.py 8180 <pin> <full path of a media file>
