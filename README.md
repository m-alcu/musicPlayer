# mp3player — skinnable MP3/M4A/WAV player (SDL3 / C++)

`build/mp3player` is a small music player with three switchable skins. It
scans a folder of `.mp3`/`.m4a`/`.wav` files, reads their tags and lets you
browse by **Artists / Albums / Songs / Years**; the Now Playing screen shows
the **embedded cover art** (JPEG/PNG, decoded with the vendored
`stb_image.h`).

```bash
./build/mp3player [music-folder]     # default: ~/Music, else assets/sounds
./build/mp3player --skin winamp      # pick a skin; F2 cycles them live
```

## Build & run

Requires **SDL3** and a C++17 compiler. `build.sh` configures (first run) and
builds via CMake:

```bash
./build.sh                # or: cmake -B build && cmake --build build
./build/mp3player
```

### Installing SDL3

- **Ubuntu/Debian:** `sudo apt install libsdl3-dev` (or build from source).
- **macOS:** `brew install sdl3`
- **From source:** https://github.com/libsdl-org/SDL

## Skins

Ten skins, all cycled live with **F2** or picked with `--skin <name>`:

- **`nano`** (default) — classic Apple iPod nano: portrait body with a
  **working click wheel** (drag the ring to scroll, click MENU / |<< / >>| /
  play-pause / center).
- **`classic`** — Apple iPod Classic: anodized-gray body, the landscape
  **split screen** (menu left, cover art / library stats right) and the big
  chrome-ring click wheel; same wheel interaction as the nano.
- **`winamp`** — Winamp-classic layout: green LCD digits (blink when
  paused), scrolling title marquee, **live spectrum analyzer** fed from the
  decoded PCM, volume + seek sliders, transport buttons, and a playlist pane
  that doubles as the library browser (shows the play queue on Now Playing;
  `<` in its header goes back).
- **`foobar`** — foobar2000: Win32 gray chrome, menu bar, toolbar with
  transport + seekbar + volume, a **columned playlist**
  (Title | Artist | Album, alternating row tint), and a status bar with the
  stream format. Single click selects, **double click plays**; Now Playing
  shows the queue with the current row marked.
- **`zune`** — Zune Metro: flat black, **oversized lowercase type** that
  bleeds off the edge, magenta accent, full-bleed square art and a hairline
  progress bar (tap it to seek, tap the art to pause).
- **`cassette`** — an animated compact cassette: the **reels spin** while
  playing and the tape pack winds from the left hub to the right as the
  track advances; tags go on the paper label. Click the reels for
  prev/next, the shell for play/pause, the counter strip to seek.
- **`vinyl`** — a turntable: the record **spins with the cover art as its
  label**, grooves and sheen included, and the **tonearm tracks progress**
  from lead-in to run-out (it rests off the platter when idle). Click the
  platter for play/pause, the brass bar to seek.
- **`car`** — a 90s CD head unit: **amber VFD** with one big scrolling text
  line, a 7-segment position clock, tick-strip progress and a row of chunky
  faceplate buttons (SRC = back, arrows scroll, SEL selects). Shallow and
  wide, so it suits automotive-ish displays.
- **`term`** — a terminal player in the cmus mould: green-on-black
  monospace, `>` cursor, ASCII `[====----]` progress bar and a blinking
  status line. Tap the bar line to seek.
- **`mini`** — a neutral, dark **320x240 landscape** UI intended for a
  Raspberry Pi or any small/touch display: single-tap rows and a big-button
  toolbar (vol−, prev, play/pause, next, vol+). For the Pi console run:

  ```bash
  ./build/mp3player --skin mini --fullscreen /path/to/music
  ```

  (Under X11/Wayland it opens a 640x480 window; on the bare console SDL3
  uses KMSDRM and the 320x240 canvas letterboxes to the display.)

## Formats, tags & art

- Tags: ID3v2.2/2.3/2.4 + ID3v1 (MP3), iTunes-style `ilst` atoms (M4A),
  RIFF `LIST INFO` (WAV). Any text encoding (Latin-1/UTF-16/UTF-8) is folded
  to the built-in 8x8 font, so accented titles render fine. Untagged files
  fall back to the file name under "Unknown Artist".
- Cover art: the ID3 `APIC` (MP3) or `covr` atom (M4A) embedded picture
  when present, otherwise a **folder image** next to the track —
  `cover`/`folder`/`front`/`album`/`art`.(png|jpg|jpeg|bmp) in any case, or
  the folder's only image file.
- Audio: MP3 via the vendored `dr_mp3.h`, M4A/AAC via the vendored
  `minimp4.h` + the system `libfaad2` (loaded with `dlopen`, so it is a
  runtime — not build — dependency; without it `.m4a` files simply fail to
  load), WAV via `SDL_LoadWAV`. Everything plays through an
  `SDL_AudioStream`; if no audio device is available the UI still works
  (and headless tests can run).

## Click wheel (mouse)

Drag around the ring to scroll (in Now Playing it sets the volume). Click:
center = select, **MENU** = back, `|<<` / `>>|` = previous / next track,
`> ||` = play/pause. The mouse wheel scrolls too.

## Keyboard

| Key                    | Action                                    |
| ---------------------- | ----------------------------------------- |
| Up / Down              | Scroll menus (Now Playing: volume)        |
| Return / Right         | Select                                    |
| Left / Esc / Backspace | Back (Now Playing: Left/Right seek ±5 s)  |
| Space                  | Play / pause                              |
| N / `.` — P / `,`      | Next / previous track                     |
| F2                     | Cycle through all ten skins               |
| Q                      | Quit                                      |

## Headless tests

```bash
./build/mp3player --selftest [dir]   # print the parsed library and exit
SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software \
  ./build/mp3player --skin winamp --shot out [dir]  # screens → out-winamp-*.bmp
```

## Layout

- `src/` — the player: `main.cpp` (modes/CLI), `core.*` (UI framework +
  menus), `skin_*.cpp` (the three skins), `library.*` (folder scan +
  grouping), `tags.*` (ID3/MP4/RIFF tag and art parsing), `playback.*`
  (decoding + SDL audio), plus the vendored single-header libraries
  `dr_mp3.h`, `minimp4.h`, `stb_image.h`.
- `assets/sounds/` — small demo library used when no folder is given and
  `~/Music` doesn't exist.
- `CMakeLists.txt` / `build.sh` — build entry points.
