# Claude World

A real-time Earth you fly around with a game controller, a keyboard and mouse,
or a Steam Controller. It started as a small demo of
[Claude](https://claude.com/claude-code), built with a friend. C++23, for
Windows, Linux and macOS.

![The Earth from space, with koi in the Atlantic](docs/earth.jpg)
![The Alps with 5x terrain and country borders](docs/alps.jpg)

- NASA imagery for the current month, with city lights on the night side
- Sun and Moon placed for the current time from JPL's DE440s ephemeris
- A scattering atmosphere, real terrain heights, country borders and names
- Demolition charges and nukes that leave craters (with undo)
- Giant koi in the oceans, and a horse at the North Pole

## Controls

A picture of the device you are using, with what everything does, is on screen
when the program starts. **Menu** (controller) or **H** (keyboard) hides it and
brings it back. Buttons light up as you press them, and you can switch devices
at any time.

| | Xbox controller | Keyboard and mouse | Steam Controller |
| --- | --- | --- | --- |
| Move over the surface | Right stick | Left drag, WASD, arrows | Right stick or pad |
| Turn and tilt | Left stick | Right drag, Q/E, R/F | Left stick |
| Zoom | Triggers | Wheel, + / - | Triggers |
| Demolition charge / nuke | A / RB | Space / N, at the pointer | R4 / R5 |
| Undo / redo crater | B / **LB**+B | Z / Y | Left pad down / up |
| Aim the crosshair | **LB** + right stick | (the pointer) | L4 + right stick or pad |
| Fly to the crosshair | **LB** + right stick click | Double-click | L5 |
| Time back / forward | D-pad left / right | , / . | Left pad left / right |
| Time step size | **LB** + D-pad left / right | [ / ] | D-pad left |
| Back to live time | **LB** + D-pad up | Backspace | B |
| Country borders | D-pad up | B | D-pad right |
| Terrain height | D-pad down | T | View |
| Grid / its labels | Y / **LB**+Y | G / L | Y / RB |
| Sun and Moon markers | **LB**+X | M | LB |
| North up / lock north | X / right stick click | X / K | X / right stick click |
| Always day | Left stick click | P | Left stick click |
| Reset the view | View | Home | A |
| Full screen / quit | | F11 / Esc | |

**LB** on an Xbox controller works like Shift: hold it for the second action.

The Steam Controller (2026) is read directly on macOS and Linux, wired or
through its Puck. macOS must grant **Input Monitoring** to the app you launch
from; Linux needs
[a udev rule](third_party/steamcontroller-api/99-steamcontroller.rules). On
Windows it works as an ordinary controller.

## Standalone executables

`scripts/bundle.sh` makes a single file with all map data inside (about 470 MB)
that runs on a machine with nothing installed:

```sh
scripts/bundle.sh windows          # dist/ClaudeWorld.exe
scripts/bundle.sh linux            # dist/ClaudeWorld-linux-x86_64
scripts/bundle.sh macos            # dist/ClaudeWorld-macos-arm64
scripts/bundle.sh all
```

- The Windows and macOS versions build on a Mac; the Linux one needs Docker.
- `--no-hires` leaves out the sharper imagery, for a file of about 130 MB.
- The programs are not signed. Windows shows "Windows protected your PC": click
  *More info*, then *Run anyway*. On a Mac, right-click the file and choose
  *Open*. On Linux, run `chmod +x` on it first.
- They need a graphics card with Direct3D 12, Vulkan or Metal; the Linux one also
  needs glibc 2.35 (Ubuntu 22.04) or newer. On slower ones
  the resolution drops while things move.

## Build and run from source

You need Clang, CMake and make. On a Mac: `xcode-select --install` and
`brew install cmake`. On Linux: Clang with libstdc++ 14 or newer, or libc++,
and [SDL's build dependencies](https://wiki.libsdl.org/SDL3/README-linux#build-dependencies).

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

You can also render a view to a file:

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
- [SDL](https://libsdl.org), [Dear ImGui](https://github.com/ocornut/imgui),
  [stb](https://github.com/nothings/stb), [zstd](https://github.com/facebook/zstd);
  DejaVu and Montserrat fonts

## License

[MIT](LICENSE). Third-party parts keep
[their own licenses](third_party/NOTICES.txt); `claude-world --licenses` prints
them all.
