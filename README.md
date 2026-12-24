# Claude World

A real-time Earth you fly around with a Steam Controller. It started as a small
demo of [Claude](https://claude.com/claude-code), built with a friend. C++23
and Metal, macOS only.

![The Earth from space, with koi in the Atlantic](docs/earth.jpg)
![The Alps with 5x terrain and country borders](docs/alps.jpg)

- NASA imagery for the current month, with city lights on the night side
- Sun and Moon placed for the current time from JPL's DE440s ephemeris
- A scattering atmosphere, real terrain heights, country borders and names
- Demolition charges and nukes that leave craters (with undo)
- Giant koi in the oceans, and a horse at the North Pole

## Build and run

You need a Mac with the Xcode command line tools (`xcode-select --install`).

```sh
git clone https://github.com/StopwatchString/claude-world.git
cd claude-world
make run
```

The first `make run` downloads the map data into `assets/`: about 550 MB on
disk. Later runs reuse it, and an interrupted download can simply be run again.

- `scripts/fetch-assets.sh --hires` adds sharper imagery (about 340 MB more).
- `make test` runs the unit tests.
- Run the program from the repo root, since it loads `assets/` from there.

## Controls

Flying around needs the 2026 Steam Controller, wired or through its wireless
Puck. macOS must grant **Input Monitoring** to the app you launch it from, such
as your terminal (System Settings → Privacy & Security). There are no keyboard
or mouse camera controls. Press Menu on the controller to see every control.

| Input | Action |
| --- | --- |
| Right stick / right trackpad | Move over the surface |
| Left stick | Turn and tilt |
| Triggers | Zoom |
| R4 / R5 | Demolition charge / nuke |
| Left trackpad down / up | Undo / redo craters |
| Left trackpad left / right | Move through time |
| D-pad right | Country borders and names |
| View | Terrain exaggeration |
| A | Reset the camera |
| Esc | Quit |

Without a controller you can still render a view to a file:

```sh
build/claude-world --capture alps.png --view 46 8 600 0 65 --terrain 5 --borders
```

The `--view` values are latitude, longitude, range in km, heading and tilt.

## Credits

- Imagery: NASA Blue Marble Next Generation and Black Marble 2016
- Sun and Moon positions: NASA/JPL DE440s
- Terrain: NOAA ETOPO1
- Country outlines: Natural Earth
- Atmosphere model: Sébastien Hillaire, 2020
- [metal-cpp](third_party/metal-cpp): Apple, under its own
  [license](third_party/metal-cpp/LICENSE.txt)
