# Bomb Jack (minimal SDL3 / C++) + iPod-style MP3 player

This repo holds two SDL3 programs that share the same vendored libraries
(`dr_mp3.h` for MP3 decoding, `stb_image.h` for PNG/JPEG):

- **`bombjack`** — the arcade port described below.
- **`mp3player`** — an MP3/WAV player styled after the classic Apple iPod
  nano. See [its section](#mp3player--ipod-nano-style-mp3wav-player) at the
  end.

## Bomb Jack

A small, single-file homage to the 1984 arcade game *Bomb Jack*. Float around
floating platforms, collect every bomb, grab the lit one to build a bonus, and
dodge the chasers.

The character sprites (Jack's stand/walk/float frames, the fuse bomb, the
flapping bird enemies) are cropped from the **official arcade Bomb Jack sprite
sheet**; the girder platform is a small pixel map. The round backdrops are the
five classic arcade scenes (Egypt, Greece, castle, city, night pyramid). Both
the sprite sheet and the backdrop strip are embedded into the binary as PNGs and
decoded at startup with the vendored, public-domain stb_image, so — together
with the bitmap font — there are **no runtime asset files** to ship. Rounds
cycle through the backdrops: round 1 shows the first, then each round advances to
the next, wrapping after the fifth.

![controls](https://img.shields.io/badge/SDL-3-blue)

## Gameplay

- Play through **30 hand-authored levels** (then they loop), each with its own
  platform layout, bomb arrangement and backdrop — including the platform-less
  "California" stages where you must float to every bomb.
- Collect **every bomb** in a round to advance to the next, harder round.
- After you grab the first bomb, one bomb always shows a **glowing fuse** that
  lights the bombs in a fixed sequence. Grab the lit ("fire") bomb to keep the
  chain going — fire bombs are worth 200 (vs 100) and count toward the
  end-of-round **Special Bonus**: catch 20–23 of them and a between-round screen
  awards 10,000–50,000 bonus points, counting up onto your score.
- Catching bombs charges the **POWER** gauge (lit bombs charge it faster). When
  it fills, a colour-cycling **P orb** appears — grab it to **freeze every
  chaser** for a few seconds.
- While frozen, touch the chasers to **destroy them** for escalating points
  (100, 200, 300, 500, 800 …); they blink as the freeze runs out.
- Beyond the patrolling birds, **mummies** drop in over time, walk and tumble
  down the platforms, and on reaching the ground **transform** into one of five
  flying chasers — spheres (home horizontally), orbs (home vertically), clubs
  (home both ways), horns (constant diagonal drift) and UFOs (dive straight at
  you). Each level's transform sequence comes from the original game data.
- Touching a chaser when *not* frozen costs a life; you respawn with brief
  invulnerability (you blink). Lose all lives and it's game over. (A mummy is
  harmless while it's still popping in.)
- Floating score popups show every point gained.
- Rounds are endless and the chasers get faster and more numerous — chase a high
  score.

## Controls

| Key            | Action                                             |
| -------------- | -------------------------------------------------- |
| Left / A       | Move left                                          |
| Right / D      | Move right                                         |
| Space / Up / W | Jump on the ground; **tap** in the air to flutter, **hold** to glide |
| R              | Restart after game over                            |
| Esc / Q        | Quit                                               |

The floaty jump is the heart of Bomb Jack: tap the jump button in mid-air to get
small upward kicks (you can hover and slowly climb), or hold it to drift down
gently.

## Sound

Music and effects are ported straight from the original Bomb Jack: jump,
footsteps, bomb pickups, the power-ball appear/collect jingles, enemy hits and
kills, bonus coins, level-clear, game-over and the in-game music loop. They live
in `assets/sounds/` (`.wav` effects + `.mp3` music, the same files as the Lua
original).

No extra library is needed — playback uses SDL3's built-in audio-stream mixing,
and MP3s are decoded with the vendored single-header [`dr_mp3.h`](src/dr_mp3.h)
(same style as `stb_image.h`). If no audio device is available the game simply
runs silently.

## Build & run

Requires **SDL3** and a C++17 compiler.

### With CMake

```bash
cmake -B build
cmake --build build
./build/bombjack
```

### Quick build

`build.sh` configures (first run) and builds via CMake:

```bash
./build.sh
./build/bombjack
```

### Headless tests

Run the simulation with scripted input and no window (also validates that every
sprite's pixel-map rows are rectangular):

```bash
./build/bombjack --selftest 600
```

Smoke-test the full render path (textures, tiled platforms, every game state)
without a display — handy for CI:

```bash
SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software ./build/bombjack --rendertest
```

## Layout

- `src/main.cpp` — the entire game (physics, rendering, font, game states).
- `CMakeLists.txt` / `build.sh` — build entry points.

## Installing SDL3

- **Ubuntu/Debian:** `sudo apt install libsdl3-dev` (or build from source).
- **macOS:** `brew install sdl3`
- **From source:** https://github.com/libsdl-org/SDL

---

## mp3player — skinnable MP3/M4A/WAV player

`build/mp3player` is a small music player with three switchable skins. It
scans a folder of `.mp3`/`.m4a`/`.wav` files, reads their tags and lets you browse
by **Artists / Albums / Songs / Years**; the Now Playing screen shows the
**embedded ID3 cover art** (JPEG/PNG, decoded with the same vendored
`stb_image.h`).

```bash
./build/mp3player [music-folder]     # default: ~/Music, else assets/sounds
./build/mp3player --skin winamp      # pick a skin; F2 cycles them live
```

### Skins

- **`nano`** (default) — classic Apple iPod nano: portrait body with a
  **working click wheel** (drag the ring to scroll, click MENU / |<< / >>| /
  play-pause / center).
- **`winamp`** — Winamp-classic layout: green LCD digits (blink when
  paused), scrolling title marquee, **live spectrum analyzer** fed from the
  decoded PCM, volume + seek sliders, transport buttons, and a playlist pane
  that doubles as the library browser (shows the play queue on Now Playing;
  `<` in its header goes back).
- **`mini`** — a neutral, dark **320x240 landscape** UI intended for a
  Raspberry Pi or any small/touch display: single-tap rows and a big-button
  toolbar (vol−, prev, play/pause, next, vol+). For the Pi console run:

  ```bash
  ./build/mp3player --skin mini --fullscreen /path/to/music
  ```

  (Under X11/Wayland it opens a 640x480 window; on the bare console SDL3
  uses KMSDRM and the 320x240 canvas letterboxes to the display.)

- Tags: ID3v2.2/2.3/2.4 + ID3v1 (MP3), iTunes-style `ilst` atoms (M4A),
  RIFF `LIST INFO` (WAV). Any text
  encoding (Latin-1/UTF-16/UTF-8) is folded to the built-in 8x8 font, so
  accented titles render fine. Untagged files fall back to the file name
  under "Unknown Artist".
- Cover art: the ID3 `APIC` (MP3) or `covr` atom (M4A) embedded picture
  when present, otherwise a
  **folder image** next to the track — `cover`/`folder`/`front`/`album`/
  `art`.(png|jpg|jpeg|bmp) in any case, or the folder's only image file.
  (`assets/sounds/cover.png` gives the game soundtrack its art this way.)
- Audio: MP3 via `dr_mp3.h`, M4A/AAC via vendored `minimp4.h` + the system
  `libfaad2` (loaded with `dlopen`, so it is a runtime — not build —
  dependency; without it `.m4a` files simply fail to load), WAV via
  `SDL_LoadWAV`, played through an `SDL_AudioStream` (same pattern as the
  game's audio layer).

### Click wheel (mouse)

Drag around the ring to scroll (in Now Playing it sets the volume). Click:
center = select, **MENU** = back, `|<<` / `>>|` = previous / next track,
`> ||` = play/pause. The mouse wheel scrolls too.

### Keyboard

| Key                    | Action                                    |
| ---------------------- | ----------------------------------------- |
| Up / Down              | Scroll menus (Now Playing: volume)        |
| Return / Right         | Select                                    |
| Left / Esc / Backspace | Back (Now Playing: Left/Right seek ±5 s)  |
| Space                  | Play / pause                              |
| N / `.` — P / `,`      | Next / previous track                     |
| F2                     | Cycle skins (nano → winamp → mini)        |
| Q                      | Quit                                      |

### Headless tests

```bash
./build/mp3player --selftest [dir]   # print the parsed library and exit
SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software \
  ./build/mp3player --skin winamp --shot out [dir]  # screens → out-winamp-*.bmp
```
