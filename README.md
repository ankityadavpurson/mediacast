# MediaCast (native)

One portable Windows exe that casts files from this PC, or links, to a DLNA TV box (Jio Set Top Box).
No installer, Python or browser. Copy `MediaCast.exe` to any writable folder and run it.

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

## Build

Needs Microsoft C++ Build Tools 2022 (C++ workload). Run `build.cmd`; the result is `dist\MediaCast.exe`.

## Code

- `src/dlna` finds the box and sends it commands
- `src/mediaserver` lets the box, and only the box, read the file being cast
- `src/engine` is the worker thread: queue, resume, polling
- `src/probe` finds a file's length (Windows Media Foundation, then `ffprobe` if present)
- `src/browser` lists folders in the background; `src/main` is the window
- `src/cli` is a command-line test tool

## Test without a TV

    python tests\fake_box.py 9100 10
    build\mediacast-cli --box http://127.0.0.1:9100/d.xml cast <file> <file>

`MediaCast.exe --box <url>` works the same way.
