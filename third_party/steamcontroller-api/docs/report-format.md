# Report format (2026 Steam Controller, `28DE:1302`)

Decoded from `build/capture.bin` (67.9 s, 18,048 records) via
`tools/parse_capture.py`. Parse the capture with that tool — do **not** read the
`.bin` raw (it is ~1.1 MB).

Record framing in the capture (per `read()` call):
`[int64 ms][int32 n][n bytes]`; the first payload byte is the HID report id.

## Input reports

### `0x42` — main input (54 bytes, ~250 Hz)

Payload bytes, 0-indexed **including** the id:

| byte | meaning |
| ---- | ------- |
| 0    | id `0x42` |
| 1    | free-running report counter (~250 Hz) — not a button |
| 2–4  | **button bitmask** (3 × 8 bits). A press sets one bit, held ~250 ms, then cleared |
| 5    | low wandering field (0x00..0x36) — not a plain button |
| 6–29 | analog + IMU; stick/trigger axes live here but were **not** cleanly isolated in this capture |
| 30,31,34,36,38,40,42,44 | high-frequency IMU/noise (change every report) — ignore for buttons |
| 46   | constant `0xff` |
| 47   | constant `0x7f` |
| 48–53| constant `0x00` |

### Button map (bytes 2–4)

All 23 app buttons below are `[P]` = physically verified (locked in); every button is
mapped. The byte/bit layout was cross-checked against the Linux kernel `hid-steam.c`
(Ibex) driver's `steam_ibex_button_mappings` and matches it.

| button       | byte | bit  | mask | conf |
| ------------ | ---- | ---- | ---- | ---- |
| A            | 2    | 0    | 0x01 | P    |
| B            | 2    | 1    | 0x02 | P    |
| X            | 2    | 2    | 0x04 | P    |
| Y            | 2    | 3    | 0x08 | P    |
| RStickClick  | 2    | 5    | 0x20 | P    |
| Menu         | 2    | 6    | 0x40 | P    |
| R4           | 2    | 7    | 0x80 | P    |
| R5           | 3    | 0    | 0x01 | P    |
| RightShoulder| 3    | 1    | 0x02 | P    |
| DPad Down    | 3    | 2    | 0x04 | P    |
| DPad Right   | 3    | 3    | 0x08 | P    |
| DPad Left    | 3    | 4    | 0x10 | P    |
| DPad Up      | 3    | 5    | 0x20 | P    |
| Select       | 3    | 6    | 0x40 | P    |
| LStickClick  | 3    | 7    | 0x80 | P    |
| Steam        | 4    | 0    | 0x01 | P    |
| L4           | 4    | 1    | 0x02 | P    |
| L5           | 4    | 2    | 0x04 | P    |
| LeftShoulder | 4    | 3    | 0x08 | P    |
| RTrackpadClick | 4   | 6    | 0x40 | P    |
| RightTrigger | 4    | 7    | 0x80 | P    |
| LTrackpadClick | 5   | 2    | 0x04 | P    |
| LeftTrigger  | 5    | 3    | 0x08 | P    |

> The earlier offset-based reconstruction from the lost capture did not survive
> physical testing (byte4·bit7 is the *right* trigger; byte4·bit0 is the Steam
> byte2·bit6 is the central Menu button; byte4·bit4 tracks right-stick movement,
> not a button (the kernel maps it to nothing). **byte2·bit4 is RESERVED**: the
> kernel maps it as `BTN_BASE` (a 5th grip-touch zone), but it is never observed in
> captures and is not user-triggerable on this firmware. Those were corrected, while
> the shoulders and L4/L5/R4/R5 assignments were physically confirmed and kept. The
> two left-side clicks and the left trigger live in the "wandering" byte5. The name
> "Start" was a mislabel of Menu.

### Analog channels (bytes 6–17)

All six analog inputs are **signed 16-bit little-endian** in bytes 6–17, range
−32768…+32767 (≈ −1…+1). Triggers are one-sided (0…+32767). Verified with `sc-analog`
(median of a held position; see `captures/analog.txt`).

| bytes | channel      | +32767          | −32768            |
| ----- | ------------ | --------------- | ----------------- |
| 6–7   | left trigger | full press      | released (0)      |
| 8–9   | right trigger| full press      | released (0)      |
| 10–11 | left stick X | right           | left              |
| 12–13 | left stick Y | up              | down              |
| 14–15 | right stick X| right          | left              |
| 16–17 | right stick Y| up             | down              |

> Resting values sit near 0 with a small offset (a few LSB). Bytes 30–45 are the
> IMU (gyro/accel) — high per-report change, not the sticks. `poll()` decodes these
> into `State::leftStick`/`rightStick` (Vec2, −1…1) and `State::leftTrigger`/
> `rightTrigger` (0…1).

### Trackpads (bytes 18–29)

Each trackpad is **3 × 16-bit little-endian** in the `0x42` report — X, Y (signed,
±32767, finger offset from center) and pressure (unsigned). At rest (no finger) all
six bytes are 0. Verified with `sc-trackpad` (see `captures/trackpad.txt`).

| bytes | channel         | notes                              |
| ----- | --------------- | ---------------------------------- |
| 18–19 | left trackpad X | signed; + = right, − = left        |
| 20–21 | left trackpad Y | signed; + = up, − = down           |
| 22–23 | left pressure   | unsigned; 0 = lifted, ≈25000 = hard|
| 24–25 | right trackpad X| signed; + = right, − = left        |
| 26–27 | right trackpad Y| signed; + = up, − = down           |
| 28–29 | right pressure  | unsigned; 0 = lifted, ≈25000 = hard|

> `poll()` decodes these into `State::leftTrackpad`/`rightTrackpad` (`pos` −1…1,
> `pressure` 0…1, `touched` = pressure > a small threshold). Trackpad **clicks** are
> the discrete buttons `LeftTrackpadClick` (byte5 bit2) and `RightTrackpadClick`
> (byte4 bit6). The `0x40` "mouse" report does **not** carry trackpad position.

### `0x41` — keyboard (9 bytes)

`[id][mod][6 keycodes][pad]`. Face A/B and the D-pad also arrive here:
A=`0x28`, B=`0x29`, D-pad `0x4f`/`0x50`/`0x51`/`0x52`. **Caveat:** the firmware's
D-pad HID usage codes are rotated relative to the physical D-pad, so do NOT use them
to infer direction — the `0x42` bits in the table above (physically verified) are the
source of truth for D-pad direction.
Note: the **Steam** button also emits `0x29` ('b') — a collision; treat the `0x42`
bits as the source of truth for button state.

### `0x40` — mouse / trackpad (6 bytes)

`[id][btns][sx][sy][sz]` — trackpad click bits in `btns` (bits 0,1 observed) and
relative slide deltas in signed `sx`/`sy`/`sz`.

### `0x43` — status (15 bytes)

Fires ~every 3.5 s. Bytes 5, 7, 8, 11 vary (likely battery / thermal); the rest are
stable in this capture.

## Not yet decoded

- Grip touch, gyro. The IMU lives in bytes 30–45 but is not decoded.
- Trackpad pressure full-scale: the 0…1 normalization uses a nominal 25000 raw
  full-press; tune if needed.

## Output reports (write)

All vendor blobs (usage page `0xff00`). The HD-haptics reports are `0x80`–`0x85`
(the 2026 "Ibex" controller); `0x87`/`0x88`/`0x89` are the *settings* reports, not
haptics. Feature reports `0x01`/`0x02` (63 bytes) are the settings/mapping interface.

### `0x80` — HD rumble (9 payload bytes) → `Controller::vibrate()`

| off | field        | size | value            |
| --- | ------------ | ---- | ---------------- |
| 0   | id           | 1    | `0x80`           |
| 1   | type         | 1    | `0x00`           |
| 2   | intensity    | 2    | `0x0000` (le16)  |
| 4   | left speed   | 2    | magnitude `0..0xFFFF` (le16) |
| 6   | left gain    | 1    | `0x02`           |
| 7   | right speed  | 2    | magnitude `0..0xFFFF` (le16) |
| 9   | right gain   | 1    | `0x00`           |

> The motor runs only while reports keep arriving — sustained rumble needs repeated
> `write()`s at ~20 Hz (one call is a single pulse). `vibrate(left, right)` maps the
> 0…1 magnitudes to the speed fields. Layout taken from the Linux kernel
> `hid-steam.c` driver (`steam_ibex_haptic_rumble`).
