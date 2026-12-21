# world-renderer — working notes

Pure C++23 Metal renderer on macOS, driven by the 2026 Steam Controller.
Goal: a real-time Earth view (atmosphere, star skybox, Sun and Moon placed
correctly for the current UTC). Current state: NASA Blue Marble Earth (month
of the current UTC date) with Black Marble city lights on the night side, Sun
and Moon placed from the JPL DE440s ephemeris for live UTC, a procedural star
sky in the celestial frame, toggleable lat/long grid, north-up orbit camera
with zoom.

## Build and run

- First, once per checkout: `scripts/fetch-assets.sh` (≈65 MB into `assets/`,
  gitignored): JPL `de440s.bsp`, Blue Marble `earth_day_MM.jpg`, Black Marble
  `earth_night.jpg`. The app runs from the repo root (relative asset paths).
- `make` → `build/world-renderer`; `make run`; `make test` (geo, astro, mesh,
  and DE440s vs JPL Horizons reference values; skipped without assets).
- `build/world-renderer [--capture out.png] [--utc 2026-12-21T17:00:00Z]
  [--view lat lon alt_km] [--grid]`. `--capture` renders one frame offscreen
  to a PNG; use it to check visual changes (screen capture of the live window
  needs Screen Recording permission for the terminal; Ghostty has it now, so
  `screencapture -x` of the live window also works).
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
- Rendering happens in the Earth-fixed frame: the Earth never moves; the
  Sun, Moon and sky are rotated into it each frame. Distances in Earth radii
  (6371 km).
- Time: UTC (`system_clock`) → JD (UT, ≈UT1) for GMST; TT = UTC + 37 s +
  32.184 s (`astro::kLeapSeconds`, update on a new leap second) → TDB ≈ TT for
  the ephemeris.
- Ephemeris: `astro::SpkFile` reads JPL SPK type-2 (Chebyshev) segments;
  `astro::sun_moon` gives geometric geocentric positions in J2000 and
  Earth-fixed. Chain: J2000 → precession (IAU 1976) → GMST spin. Nutation,
  aberration, light time, polar motion ignored (< ~0.015 deg total).
  Verified against JPL Horizons in `tests/tests.cpp`.
- Camera: `app::OrbitCamera` = lat/lon it sits over + altitude; always looks
  at the Earth's centre with +Z (north) up; latitude clamped to ±89.
- Clip depth 0..1, CCW front faces, sRGB drawable (shader outputs are linear).
- Code style: the user's C++ style guide (`cpp-style-guide` skill).

## Controls

- Right stick: continuous orbit (90 deg/s at the default altitude, scaled by
  altitude). "Grab" semantics: pushing right moves the facing surface right.
- Right trackpad: detents. Each `2 / ticks_across_pad` of finger travel per
  axis orbits exactly 1 deg and fires one haptic pulse on the right pad.
- Triggers: zoom (right in, left out), 19 km to 765,000 km altitude.
- Y: lat/long grid (15/5/1 deg by altitude) plus sub-solar (yellow) and
  sub-lunar (white) markers.
- Left trackpad left/right: time, one step per detent (haptic tick on the
  left pad). D-pad left/right: step size (1 min .. 30 days, default 10 min).
  B: back to live time. Crossing a month swaps in that month's Blue Marble.
- D-pad up/down: trackpad ticks across the pad (sensitivity), x1.25 per press.
- A: reset the camera. Esc / Cmd-Q / close: quit.

## Roadmap

1. Sphere demo with controller — done.
2. Earth surface, UTC-driven Sun/Moon from DE440s, day/night, grid, zoom — done.
3. Real star catalog skybox (e.g. Hipparcos/Yale BSC) in the J2000 frame.
4. Atmospheric scattering (replaces the placeholder limb haze in `earth_fs`).
5. Moon texture and orientation (libration); clouds; time controls.
