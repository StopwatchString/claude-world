# claude-world — working notes

C++23 Earth renderer for Windows, Linux and macOS on SDL3 (window, gamepads,
SDL_GPU: Direct3D 12 / Vulkan / Metal), driven by an Xbox-style controller,
keyboard and mouse, or the 2026 Steam Controller.
Goal: a real-time Earth view (atmosphere, star skybox, Sun and Moon placed
correctly for the current UTC). Current state: a single full-screen ray-traced
pass: NASA Blue Marble Earth (month of the current UTC date) with Black Marble
city lights, Hillaire 2020 atmosphere (sky, limb, aerial-perspective haze down
at the surface), Sun and Moon from the JPL DE440s ephemeris, a procedural star
sky in the celestial frame, a lat/long grid down to arc-seconds, a camera that
orbits a focus point on the surface, and an on-screen status/controls panel.

## Build and run

- Map data: `make run` and `make assets` run `scripts/fetch-assets.sh`, which
  downloads whatever is missing into `assets/` (gitignored): JPL `de440s.bsp`, Blue Marble `earth_day_MM.jpg`, Black Marble
  `earth_night.jpg`, Natural Earth country outlines
  `ne_10m_admin_0_countries.shp/.dbf` (optional), NOAA ETOPO1 ground heights `etopo1_ice_g_i2.bin`
  (≈320 MB download, 467 MB unpacked; optional: without it the Earth is a
  sea-level sphere). `scripts/fetch-assets.sh --hires` adds the 21600x10800
  months (`earth_day_MM_hires.jpg`, ≈340 MB total, 2 km/pixel), which the app
  prefers when present. The app runs from the repo root (relative asset paths;
  a worktree can symlink `assets` to the main checkout's).
- CMake, wrapped by the Makefile: `make` → `build/claude-world`; `make run`;
  `make test` (geo, dms, camera, astro, input, BC7, and DE440s vs JPL Horizons
  reference values; data tests are skipped without assets). SDL and zstd
  sources come from `scripts/fetch-deps.sh` (pinned, checksummed). Clang only:
  `src/compat/simd/simd.h` stands in for Apple's `<simd/simd.h>` elsewhere and
  uses the same vector extension. Add functions there when using new ones.
- `scripts/bundle.sh windows|linux|macos|all` → `dist/`: one executable with
  all data inside. `tools/pack_assets.cpp` packs `assets/` (format:
  `src/assets/pack_format.h`), `src/assets/embed.S.in` links it in with
  `.incbin`, `assets::load()` reads from the pack or from `./assets`. Windows is
  cross-compiled with llvm-mingw (static), Linux in Docker
  (`packaging/linux.Dockerfile`, Debian 12 glibc).
- `build/claude-world [--capture out.png] [--bench] [--utc
  2026-12-21T17:00:00Z] [--view lat lon range_km heading_deg tilt_deg]
  [--grid off|degrees|dms] [--borders] [--no-help] [--no-panel] [--no-labels] [--no-markers]
  [--terrain 0|1|2|5|10] [--always-day] [--aim x y] [--fire charge|nuke]
  [--blast-age s]`. `--fire` sets one off at the crosshair (`--aim`, NDC)
  and captures `--blast-age` seconds later. `--capture` renders one 2560x1600
  frame offscreen to a PNG; use it to check visual changes. `--bench` prints
  the average time per frame for that view. `--controls keyboard|gamepad|steam`
  picks the help card shown, `--shifted` shows it with LB held, `--render-scale`
  fixes the scene resolution. `SDL_GPU_DRIVER=vulkan|direct3d12|metal` picks the
  API; `CLAUDE_WORLD_GPU_DEBUG=1` turns on its validation.
  `screencapture -x` of the live
  window also works (Ghostty has Screen Recording permission).
- Shaders are HLSL in `shaders/`, compiled ahead of time to DXIL, SPIR-V and MSL
  into `src/render/shader_data.cpp` (committed) by `make shaders`. That needs DXC
  and spirv-cross: `scripts/build-shader-tools.sh` builds them. Bindings follow
  SDL_GPU's rules (textures, then storage buffers in space2; uniforms in space3;
  vertex: space0 / space1); keep C++ and HLSL struct layouts in step.
- Steam Controller library: vendored in `third_party/steamcontroller-api` (see
  `VENDORED.txt`). Change it in its own repo, then re-copy. macOS and Linux only;
  elsewhere SDL handles the controller as a gamepad.
  Reading the controller needs the Input Monitoring permission for the
  launching app (e.g. Ghostty).
- Vendored unmodified in `third_party`: Dear ImGui, stb, fonts. Update
  `third_party/NOTICES.txt` when that changes (`--licenses` prints it).

## Conventions (keep these stable: the Earth work depends on them)

- World frame = Earth-centred, Earth-fixed, unit radius: +Z north pole,
  +X lat 0 / lon 0, +Y lat 0 / lon 90 E. Right-handed. `src/geo/geo.h`.
- Positions are `geo::LatLon` in degrees: lat [-90, 90] north positive, lon
  (-180, 180] east positive.
- Rendering happens in the Earth-fixed frame: the Earth never moves; the
  Sun, Moon and sky are rotated into it each frame. Distances in km (Earth is
  a 6371 km sphere plus ETOPO1 ground heights; seas are flat at sea level). The CPU
  keeps the camera in double precision; the shader gets `c = h(2R + h)` for
  precise near-surface ray-sphere hits.
- Time: UTC (`system_clock`) → JD (UT, ≈UT1) for GMST; TT = UTC + 37 s +
  32.184 s (`astro::kLeapSeconds`, update on a new leap second) → TDB ≈ TT for
  the ephemeris.
- Ephemeris: `astro::SpkFile` reads JPL SPK type-2 (Chebyshev) segments;
  `astro::sun_moon` gives geometric geocentric positions in J2000 and
  Earth-fixed. Chain: J2000 → precession (IAU 1976) → GMST spin. Nutation,
  aberration, light time, polar motion ignored (< ~0.015 deg total).
  Verified against JPL Horizons in `tests/tests.cpp`.
- Terrain: `geo::ElevationMap` (ETOPO1, 1 arc-minute, below-sea-level
  clamped to 0) on the CPU for collision, and an R16Snorm (or R32Float) texture array
  (+ a 1-degree grid of max height and max slope) on the GPU. The shader ray
  marches the height field with slope-bounded steps, bisects the crossing,
  filters heights exactly (not by hardware) when a sample spans 2+ pixels,
  and lights slopes from the height gradient. `app::Terrain` carries the
  map, the exaggeration (1x/2x/5x/10x/off) and the craters.
- Country borders: `geo::build_border_map` merges the Natural Earth outlines
  into unique segments that know the country on each side, at 5 levels of
  detail (chains between junctions are simplified once, so neighbours stay
  joined), listed by index per lat/long grid cell. The scene shader finds the nearest
  segment to each ground pixel, in screen pixels on the ground's plane, and
  uses the color of the side it is on: no line geometry, so nothing overlaps
  or clips into terrain. Positions are fixed-point offsets from the point
  below the camera (steady at street level).
- Country names (`src/app/country_labels.cpp`), every frame on the CPU: the
  outlines are clipped to the view and the name goes on the centroid of the
  visible part. Every sovereign country in view must be named: crowded names
  shrink, then move, with a leader line. Only `CountryLabel::minor` specks may
  be dropped. Text is a distance-field atlas (`src/ui/label_atlas.cpp`).
- Craters (`src/app/terrain.cpp`, `app::Crater`): analytic bowl + rim
  offsets on top of the height field, same profile on CPU and GPU; the
  ground never goes below sea level. They live in an `app::EditTimeline`
  (undo/redo; a new edit drops the redo tail). The GPU gets the 32 craters
  nearest the camera; each pixel marches with the ≤ 4 whose bounding sphere
  its ray passes (a second, crater-free march variant serves other pixels).
- Explosions (`src/app/blasts.cpp`): effects are analytic in the blast's age
  (no particle state), drawn as Puff (lit lumpy ball) and Glow (additive)
  marker quads sorted back to front. Charge: crater radius 20% of the aim distance.
  Nuke: fixed ~10 kt look (flash, fireball, stem, rolling cap, base surge,
  ~40 s), shake arriving at the speed of sound.
- North Pole horse: an SDF in the scene shader (`trace_horse`). Its state
  (`src/app/horse.cpp`) derives from the applied craters: a blast that
  reaches the pole launches it, tumbles it about its body and lands it
  charred and dead on its back (limp neck, crossed-out eyes, "(dead)" label);
  undo restores it.
- Fish (`src/app/fish.cpp`): hundreds of giant koi (77-380 km long).
  `stock_oceans` spreads them evenly at startup and keeps the loops that stay
  at sea on the elevation map (a few hand-placed ones without it); pose is a
  function of the app clock only. The shader (`fish_at`) paints those above the
  horizon on the sea surface, so there is no geometry to collide with. While
  one is visibly on screen the main loop draws at full rate.
- Always-day (`light_dir.w = 2`): every point is lit by a sun 50° up toward
  the camera's north-west, laid into the local horizontal; no Sun disc.
- Camera: `app::SurfaceCamera` = focus lat/lon on the surface, heading (0 =
  north at the top of the screen), tilt (0 = straight down, toward 89 = at the
  horizon) and range (20 m .. 800,000 km). `constrain(camera, terrain)`
  puts the focus on the ground and lowers the tilt so the camera stays ≥ 5 m
  above the ground below it. The focus is always at screen
  centre (orange reticle); the crosshair can be detached from it (red,
  `FrameParams::aim_ndc`) to aim explosions.
- Atmosphere: Hillaire 2020 parameters (Rayleigh, Mie, ozone; 100 km thick).
  Transmittance and multiple-scattering LUTs are built once at startup by
  fragment passes; each pixel ray-marches 32 steps for sky and aerial
  perspective. ACES tonemap; `kExposure` in `main.cpp`.
- Day/night textures are 2D texture arrays: images wider than 16384 are cut
  into west-to-east slices that overlap by 256+ columns, wrapping at 180°
  (`src/render/world_map.cpp`), so there is no seam at 0° or 180°. Decoding, mip
  levels and BC7 compression run on worker threads; `app::DayMaps` shows a
  month's small map first, then streams the 21600x10800 one in.
- User interface (`src/ui/overlay.cpp`): Dear ImGui status panel, hint line and
  the help card (`src/ui/help_card.cpp`), which draws the device in use with live
  highlights. When a control changes, change it in `src/input/*`, the help card,
  the hint line and README.
- Input: each device in `src/input/` turns into an `input::FrameInput`;
  `input::Input` merges them and remembers the one used last.
- Slow graphics: `app::RenderScale` lowers the ray-traced scene's resolution
  while things move. Annotations and the interface are always full resolution.
- Annotations (`src/app/annotations.cpp`), rebuilt every frame on the CPU:
  grid labels on the lines crossing the focus (step = finest grid level with
  ≥ 56 pt between labels), Sun/Moon highlight rings (dashed when behind the
  Earth) or edge arrows when off screen, with elevation above the camera's
  horizontal, and "overhead" points on the ground. Text uses a DejaVu Sans Mono glyph
  atlas (`src/ui/glyph_atlas.cpp`); markers are SDF quads. Labels never
  overlap each other, the panel or the reticle.
- Power: the main loop draws at the display's rate only while the picture
  changes (`ViewState` in `main.cpp`, blasts, the horse up close, fish in view) and 0.5 s
  after; a still picture is redrawn 4x/s, a hidden window never. Anything new
  that alters the picture must be added to `ViewState`, or it will lag.
- The scene and annotations blend in linear light in an sRGB offscreen target;
  `copy.frag` encodes it for the window, and Dear ImGui draws on top.
- Code style: the user's C++ style guide (`cpp-style-guide` skill).

## Controls (Steam Controller)

The other two schemes are in README.md; on a gamepad, holding LB selects a
second set of actions.

- Right stick: pan the focus, speed scaled by range. "Grab" semantics.
- Right trackpad: detents. Each `2 / ticks_across_pad` of finger travel moves
  the focus by one "nice" lat/long step (≈2% of the range: 2°, 10′, 30″ …;
  shown in the panel) and fires one haptic pulse on the right pad.
- Left stick: x heading, y tilt (orbit around the focus).
- Triggers: zoom (right in, left out).
- Y: grid off → degrees → degrees + arc-minutes (cyan) + arc-seconds (pink);
  levels fade in by on-screen spacing. Equator/prime meridian gold.
- X: north up, look straight down. Menu: panel with status + controls →
  status only → hidden.
- View: terrain exaggeration 1x → 2x → 5x → 10x → off.
- Left bumper: Sun/Moon highlights. Right bumper: grid labels (shown while
  the grid is on).
- Left trackpad left/right: time, one step per detent (haptic tick on the
  left pad). D-pad left: cycles the step size (1 min .. 30 days, default 10 min).
  B: back to live time. Crossing a month swaps in that month's Blue Marble.
- D-pad right: country borders and names.
- D-pad up/down: trackpad ticks across the pad (sensitivity), x1.25 per press.
- A: reset the camera. Esc / closing the window: quit.
- R4: demolition charge, R5: tactical nuke, both at the crosshair (rumble).
- Hold L4: aim. The right stick moves the crosshair, a finger on the right
  pad points it directly; the camera stays put. L5: fly the focus to the
  crosshair (re-centres it).
- Left trackpad down/up: undo/redo craters (one per ~1/4 pad of travel).
- Left stick click: always-day. Right stick click: north lock (heading 0,
  left stick x ignored).

## Roadmap

1. Sphere demo with controller — done.
2. Earth surface, UTC-driven Sun/Moon from DE440s, day/night, grid, zoom — done.
3. Real star catalog skybox (e.g. Hipparcos/Yale BSC) in the J2000 frame.
4. Atmospheric scattering (Hillaire 2020) and surface camera — done.
5. Terrain elevation (ETOPO1) with collision — done. Possible next: terrain
   shadows at low sun; higher-resolution heights for small areas.
6. Streamed imagery for close zoom (e.g. NASA GIBS WMTS tiles) — not yet; the
   user asked not to build live fetching for now.
7. Moon texture and orientation (libration); clouds.
