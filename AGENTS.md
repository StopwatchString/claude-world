# world-renderer — working notes

Pure C++23 Metal renderer on macOS, driven by the 2026 Steam Controller.
Goal: a real-time Earth view (atmosphere, star skybox, Sun and Moon placed
correctly for the current UTC). Current state: a lit, vertex-colored lat/lon
sphere in a procedural star sky, with the camera orbiting it via the controller.

## Build and run

- `make` → `build/world-renderer`; `make run`; `make test` (geo, astro, mesh).
- `build/world-renderer --capture out.png [yaw pitch]` renders one frame
  offscreen to a PNG. Use it to check visual changes: screen capture of the
  live window needs a Screen Recording permission the terminal may not have.
- Shaders are MSL source compiled at runtime (`src/render/shaders.cpp`), since
  full Xcode (offline `metal` compiler, GPU debugger) is not installed yet.
- Steam Controller library: separate repo, built via its own Makefile
  (`SC_DIR`, default `~/dev/steamcontroller-api`). Never copy its code here.
  Reading the controller needs the Input Monitoring permission for the
  launching app (e.g. Ghostty).
- metal-cpp is vendored unmodified in `third_party/metal-cpp` (see
  `VENDORED.txt`). Windowing is a small Objective-C-runtime shim
  (`src/app/window.cpp`), not metal-cpp-extensions.

## Conventions (keep these stable: the Earth work depends on them)

- World frame = Earth-centred, Earth-fixed, unit radius: +Z north pole,
  +X lat 0 / lon 0, +Y lat 0 / lon 90 E. Right-handed. `src/geo/geo.h`.
- Positions are `geo::LatLon` in degrees: lat [-90, 90] north positive, lon
  (-180, 180] east positive.
- Time: `std::chrono::system_clock` UTC → `astro::julian_date` →
  `astro::gmst_degrees` (UTC used as UT1). Earth rotation about +Z relative to
  the celestial frame is GMST.
- Camera: orbits the origin (quaternion `orbit` in `main.cpp`; at identity
  it sits on +X with +Z up, so view-right is +Y). The planet stays in the
  world frame (`planet_model`, identity until GMST rotation lands) and the
  star sky is fixed in world space, so stars move as the camera orbits.
- Clip depth 0..1, CCW front faces, sRGB drawable (shader outputs are linear).
- Code style: the user's C++ style guide (`cpp-style-guide` skill).

## Controls

- Right stick: continuous camera orbit (up to 180 deg/s, squared response).
- Right trackpad: detents. Each `2 / ticks_across_pad` of finger travel per
  axis orbits exactly 1 deg and fires one haptic pulse on the right pad.
- D-pad up/down: trackpad ticks across the pad (sensitivity), x1.25 per press.
- A: reset the camera. Esc / Cmd-Q / close: quit.

## Roadmap

1. Sphere demo with controller — done.
2. Earth: textured globe sampled by lat/lon, oriented by GMST.
3. Star skybox in the celestial (equatorial) frame; rotate by GMST.
4. Sun and Moon positions from UTC (low-precision ephemerides), sun-driven
   lighting, day/night terminator.
5. Atmospheric scattering (replaces the placeholder rim in `sphere_fs`).
