#!/usr/bin/env python3
"""Segment an sc-probe capture into 'held-position' plateaus and print the
0x42 analog-region byte values for each, so we can map bytes -> stick/trigger
axes. Read-only; prints a compact table.

Usage: python3 tools/analyze_analog.py captures/capture.bin
"""
import sys

CAND = [6, 7, 8, 9, 13, 15, 18, 19, 20, 21]  # low-change analog bytes (excl. jittery 11,17)
ALL = list(range(6, 22))                             # all analog bytes to show


def main(path):
    data = open(path, "rb").read()
    i = 0
    reports = []  # (t_ms, bytes)
    while i + 12 <= len(data):
        import struct
        t, n = struct.unpack_from("<qI", data, i)
        i += 12
        if n <= 0 or i + n > len(data):
            break
        reports.append((t, data[i:i + n]))
        i += n

    # keep only 0x42 reports with enough length
    main = [(t, b) for t, b in reports if len(b) >= 6 and b[0] == 0x42]
    if not main:
        print("no 0x42 reports")
        return

    # Detect plateaus: a signature over CAND bytes; a stable segment lasts >400ms.
    segs = []  # (start_t, end_t, cnt, {byte: value})
    cur_sig = None
    cur_start = None
    cur_end = None
    cur_sum = None   # {byte: sum}
    cur_cnt = 0
    for t, b in main:
        sig = tuple(b[x] >> 4 for x in CAND)  # top 4 bits: tolerate LSB jitter
        if sig != cur_sig:
            if cur_start is not None and (cur_end - cur_start) > 300 and cur_cnt:
                segs.append((cur_start, cur_end, cur_cnt, {x: cur_sum[x] // cur_cnt for x in ALL}))
            cur_sig = sig
            cur_start = t
            cur_end = t
            cur_sum = {x: b[x] for x in ALL}
            cur_cnt = 1
        else:
            cur_end = t
            cur_cnt += 1
            for x in ALL:
                cur_sum[x] += b[x]
    if cur_start is not None and (cur_end - cur_start) > 300 and cur_cnt:
        segs.append((cur_start, cur_end, cur_cnt, {x: cur_sum[x] // cur_cnt for x in ALL}))

    print(f"# {len(main)} 0x42 reports, span {main[0][0]}..{main[-1][0]} ms")
    print(f"# {len(segs)} stable plateaus (>300 ms, top-4-bit sig); analog bytes 6-21 (hex)\n")
    hdr = "t0(ms)   dur(ms)  n   " + " ".join(f"b{x:<3d}" for x in ALL)
    print(hdr)
    for (t0, t1, cnt, v) in segs:
        row = " ".join(f"{v[x]:02x}" for x in ALL)
        print(f"{t0:<8d} {t1 - t0:<8d}  {cnt:<4d} " + row)


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "captures/capture.bin")
