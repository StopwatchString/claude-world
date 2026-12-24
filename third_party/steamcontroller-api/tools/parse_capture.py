#!/usr/bin/env python3
"""Parse a sc-probe capture.bin into a compact, token-efficient report.

Record format (per read() call): [int64 ms][int32 n][n bytes].
The leading byte of the payload is the HID report id.

The point of this tool: reduce a ~1MB raw capture to a few KB of text that is
good enough to (a) confirm which report carries which input and (b) read off
the byte -> button map for the main report 0x42.

Facts established from the first capture (see AGENTS.md):
  * 0x42 main report, 54 bytes: [id][c0][c1][btn2][btn3][btn4][field5][analog...][noise]
      - bytes 0,1        : id + free-running report counter
      - bytes 2,3,4      : BUTTON bitmask (3 x 8 bits); a press sets ONE bit,
                           held ~250ms, then cleared. This is the reliable map.
      - byte 5           : low, wandering field (not a plain button)
      - bytes 10,12,14,16,30,31,34,36,38,40,42,44 : high-frequency IMU/noise
        (change on ~every report; ignore for button mapping)
      - bytes 46..53     : constant in this capture
  * 0x41 keyboard (9 B): [id][mod][6 keycodes][pad] — face A/B + D-pad also
    arrive here; use it to cross-check the 0x42 button bits.
  * 0x40 mouse   (6 B): [id][btns][sx][sy][sz] — trackpad clicks + relative move.
  * 0x43 status  (15 B): ~every 3.5s, two fields vary (likely battery).

Usage:
    python3 tools/parse_capture.py [capture.bin]
"""
import struct
import sys
from collections import Counter, defaultdict

# ---- HID usage IDs we care about (keyboard report) ----
KEY = {
    0x28: "a", 0x29: "b", 0x2c: "x", 0x2d: "y",
    0x4f: "DPAD_UP", 0x50: "DPAD_LEFT", 0x51: "DPAD_RIGHT", 0x52: "DPAD_DOWN",
}
MOD_NAMES = ["LCTRL", "LSHIFT", "LALT", "LGUI",
             "RCTRL", "RSHIFT", "RALT", "RGUI"]

# The capture checklist from plan.md, in order. Discrete (non-analog) button
# events in the capture are matched to this sequence to name unknown bits.
# NOTE: the left trigger IS a button bit (offset correction) — include it. The
# right trigger, trackpad touch/slide and stick circle/click are messy/multi-event
# and are deliberately left out of this discrete sequence.
CHECKLIST = [
    "A", "B", "X", "Y", "LB", "RB",
    "LEFT_TRIGGER", "L4", "L5", "R4", "R5", "Menu", "Steam",
    "L_TRACKPAD_CLICK", "R_TRACKPAD_CLICK",
    "DPAD_UP", "DPAD_DOWN", "DPAD_LEFT", "DPAD_RIGHT",
]


def parse(path):
    data = open(path, "rb").read()
    off = 0
    recs = []
    while off + 12 <= len(data):
        ms, ln = struct.unpack_from("<qI", data, off)
        payload = data[off + 12: off + 12 + ln]
        if len(payload) < ln:
            print(f"[warn] truncated record at offset {off}", file=sys.stderr)
            break
        recs.append((ms, payload))
        off += 12 + ln
    return data, recs


def keyname(b):
    return KEY.get(b, f"0x{b:02x}") if b else None


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else "build/capture.bin"
    data, recs = parse(path)

    byid = defaultdict(list)
    for ms, p in recs:
        if p:
            byid[p[0]].append((ms, p))

    print(f"# capture: {path}")
    print(f"# size={len(data)}B records={len(recs)} "
          f"span={recs[0][0]}..{recs[-1][0]}ms ({(recs[-1][0]-recs[0][0])/1000:.1f}s)")
    for k in sorted(byid):
        lcs = Counter(len(p) for _, p in byid[k])
        print(f"#   0x{k:02x}: {len(byid[k])} reports, lens {dict(lcs)}")

    # ---------- 0x41 keyboard (cross-check source) ----------
    print("\n## 0x41 keyboard  [id][mod][k0..k5][pad]  (face A/B + D-pad also here)")
    for ms, p in byid.get(0x41, []):
        keys = [keyname(b) for b in p[2:8] if b]
        mods = [MOD_NAMES[i] for i in range(8) if p[1] & (1 << i)]
        print(f"  {ms:>6}  mod={p[1]:02x} keys=[{'+'.join(keys) or '-'}]"
              + (f" mods={','.join(mods)}" if mods else ""))

    # ---------- 0x40 mouse (trackpad) ----------
    print("\n## 0x40 mouse  [id][btns][sx][sy][sz]  (trackpad clicks + relative move)")
    btns, mx, my, mz, withd = 0, 0, 0, 0, 0
    for ms, p in byid.get(0x40, []):
        x, y, z = struct.unpack_from("<bbb", p, 2)
        if x or y or z:
            withd += 1
            mx += x
            my += y
            mz += z
        if p[1] != btns:
            print(f"  {ms:>6}  btn {btns:#04x} -> {p[1]:#04x}")
            btns = p[1]
    print(f"  move: {withd}/{len(byid.get(0x40, []))} reports had delta; "
          f"sum d(x,y,z)=({mx},{my},{mz})")

    # ---------- 0x42 button field (bytes 2,3,4) transitions ----------
    main = byid.get(0x42, [])
    print(f"\n## 0x42 button field = bytes 2,3,4  (a press sets one bit, ~250ms)")
    events = []  # (ms, byte_index, bit_value)
    prev = None
    for ms, p in main:
        f = (p[2], p[3], p[4])
        if prev is None or f != prev[1]:
            events.append((ms, f))
            prev = (ms, f)
    # derive which single byte+bit flipped vs the previous stable state
    last = (0, 0, 0)
    for ms, f in events:
        for j in range(3):
            diff = f[j] ^ last[j]
            if diff:
                bit = diff.bit_length() - 1
                byte = 2 + j
                print(f"  {ms:>6}  byte{byte} bit{bit}  (0x{diff:02x})  "
                      f"field2-4 = {f[0]:02x} {f[1]:02x} {f[2]:02x}")
        last = f

    # ---------- auto-map discrete button events to the checklist ----------
    print("\n## auto-map: discrete button events -> checklist order")
    print("   (matches the first len(CHECKLIST) single-bit presses; verify!)")
    discrete = []
    last = (0, 0, 0)
    for ms, f in events:
        # a "discrete press" = a field that has exactly one bit set across
        # bytes 2-4 (the stable held state), i.e. the peak of a press.
        pop = bin(f[0] | f[1] | f[2]).count("1")
        if pop == 1 and ms - (discrete[-1][0] if discrete else -10**9) > 200:
            byte = 2 + (0 if f[0] else (1 if f[1] else 2))
            val = f[0] or f[1] or f[2]
            bit = val.bit_length() - 1
            discrete.append((ms, byte, bit))
    for i, (ms, byte, bit) in enumerate(discrete):
        name = CHECKLIST[i] if i < len(CHECKLIST) else "?"
        print(f"  [{i:>2}] t={ms:>6}  byte{byte} bit{bit} (0x{1 << bit:02x})  = {name}")

    # ---------- 0x42 per-byte change stats ----------
    print("\n## 0x42 per-byte stats (min..max, #changes)")
    first = main[0][1]
    mn = bytearray(first)
    mx2 = bytearray(first)
    changes = Counter()
    prevp = first
    for _, p in main:
        for j in range(len(p)):
            mn[j] = min(mn[j], p[j])
            mx2[j] = max(mx2[j], p[j])
            if p[j] != prevp[j]:
                changes[j] += 1
        prevp = p
    for j in range(len(first)):
        rng = f"const 0x{mn[j]:02x}" if mn[j] == mx2[j] else f"0x{mn[j]:02x}..0x{mx2[j]:02x}"
        tag = "  <== button" if 2 <= j <= 4 else ""
        print(f"  byte {j:>2}: {rng:<16} changes={changes[j]:>5}{tag}")

    # ---------- 0x43 status ----------
    st = byid.get(0x43, [])
    if st:
        print(f"\n## 0x43 status: {len(st)} reports; varying fields (after id)")
        first = st[0][1]
        mn = bytearray(first)
        mx2 = bytearray(first)
        for _, p in st:
            for j in range(len(p)):
                mn[j] = min(mn[j], p[j])
                mx2[j] = max(mx2[j], p[j])
        for j in range(len(first)):
            if mn[j] != mx2[j]:
                print(f"  byte {j:>2}: 0x{mn[j]:02x}..0x{mx2[j]:02x}")


if __name__ == "__main__":
    main()
