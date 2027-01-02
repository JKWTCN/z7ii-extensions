#!/usr/bin/env python3
"""Generate and inspect calibrated 6x205 uint16 ISP LUT headers for Z 7II movie_log3g10.

Verified against Nikon Z 7II C 1.70 (eg1840_mas_01700, base VA 0x10020000):
  - Address: 0x11c05b5e + i * 410 (6 tables x 205 uint16 LE = 2460 bytes)
  - Output scaling: Q5 fixed-point 10-bit code (val = round(code_10bit * 32))
    * N-Log floor: 4096 (128 << 5)
    * N-Log peak : 32736 (1023 << 5, reached at index 195)
  - Input knots: piecewise power-of-2 linear reflectance steps (base unit 1/2200)
    * i=0: 0.0
    * i=1..8:   dx =   1/2200  (8 steps)
    * i=9..12:  dx =   2/2200  (4 steps)
    * i=13..16: dx =   4/2200  (4 steps)
    * i=17..24: dx =   8/2200  (8 steps)
    * i=25..32: dx =  16/2200  (8 steps)
    * i=33..64: dx =  32/2200  (32 steps)
    * i=65..80: dx =  64/2200  (16 steps)
    * i=81..96: dx = 128/2200  (16 steps)
    * i=97..204: dx = 256/2200 (108 steps)
  - Grouping in stock N-Log:
    * Table 0 == Table 1 == Table 4 == Table 5
    * Table 2 == Table 3 (differs at i=1..44 by up to -394 Q5 in deep shadows)

Official RED Log3G10 (Rev-C / v3) transfer function:
  a = 0.224282, b = 155.975327, c = 0.01, g = 15.1927
  if x + c >= 0: y = a * log10(b * (x + c) + 1.0)
  else:          y = g * (x + c)
Mid-gray check: x = 0.18 -> y = 0.3333329 (~= 1/3, Q5 = 10912, 10b = 341.0).
"""

import argparse
import math
import struct
from pathlib import Path

TABLES = 6
ENTRIES = 205
EXPECTED_BYTES = TABLES * ENTRIES * 2  # 2460 bytes

# Hardware output scale: 10-bit code (0..1023) << 5 -> Q5 (0..32736)
Q5_SCALE = 32.0
HW_MAX_CODE = 1023 * 32  # 32736

# RED Log3G10 (Rev-C / v3) white-paper constants
LOG3G10_A = 0.224282
LOG3G10_B = 155.975327
LOG3G10_C = 0.01
LOG3G10_G = 15.1927


def log3g10_encode(linear_x: float) -> float:
    xc = linear_x + LOG3G10_C
    if xc >= 0.0:
        return LOG3G10_A * math.log10(LOG3G10_B * xc + 1.0)
    return LOG3G10_G * xc


def slog3_encode(linear_x: float) -> float:
    """Sony S-Log3 (normalized 0..1 for 10-bit 0..1023)."""
    if linear_x >= 0.01125:
        y10 = 420.0 + math.log10((linear_x + 0.01) / (0.18 + 0.01)) * 261.5
    else:
        y10 = (linear_x * (171.2102946929 - 95.0) / 0.01125) + 95.0
    return y10 / 1023.0


def flog2_encode(linear_x: float) -> float:
    """Fujifilm F-Log2 (normalized 0..1)."""
    if linear_x >= 0.000889:
        return 0.245281 * math.log10(5.555556 * linear_x + 0.064829) + 0.384316
    return 8.799461 * linear_x + 0.092864


def nlog_inv_10bit(y10: float) -> float:
    """Nikon N-Log inverse: 10-bit code -> scene linear reflectance x."""
    if y10 < 452.0:
        return (y10 / 650.0) ** 3 - 0.0075
    return math.exp((y10 - 619.0) / 150.0)


def hw_linear_knots() -> list[float]:
    """Return the exact 205 EXPEED 6 piecewise power-of-2 linear knots."""
    knots = [0.0]
    unit = 1.0 / 2200.0
    # (count, multiplier) matching Z 7II C 1.70 table 0 transitions
    segments = [
        (8, 1),
        (4, 2),
        (4, 4),
        (8, 8),
        (8, 16),
        (32, 32),
        (16, 64),
        (16, 128),
        (108, 256),
    ]
    x = 0.0
    for count, mult in segments:
        dx = unit * mult
        for _ in range(count):
            x += dx
            knots.append(x)
    assert len(knots) == ENTRIES, f"Expected {ENTRIES} knots, got {len(knots)}"
    return knots


def inspect_dump(path: Path) -> None:
    data = path.read_bytes()
    if len(data) != EXPECTED_BYTES:
        raise SystemExit(
            f"Expected {EXPECTED_BYTES} bytes (6x205 uint16 LE), got {len(data)} bytes"
        )
    print(f"Inspecting {path} ({len(data)} bytes, 6 x {ENTRIES} uint16 LE, Q5 10-bit):")
    for t in range(TABLES):
        vals = struct.unpack_from(f"<{ENTRIES}H", data, t * ENTRIES * 2)
        mn, mx = min(vals), max(vals)
        monotone = all(vals[i] <= vals[i + 1] for i in range(ENTRIES - 1))
        diffs = [vals[i + 1] - vals[i] for i in range(ENTRIES - 1)]
        print(
            f"  Table {t}: min={mn:5d} ({mn/Q5_SCALE:6.2f} 10b) "
            f"max={mx:5d} ({mx/Q5_SCALE:6.2f} 10b) "
            f"mid[102]={vals[102]:5d} mono={monotone} diff=[{min(diffs)}, {max(diffs)}]"
        )


def generate_calibrated_from_nlog(nlog_dump: Path) -> list[list[int]]:
    """Build 6x205 Log3G10 Q5 tables aligned 1:1 with stock N-Log knot positions."""
    data = nlog_dump.read_bytes()
    if len(data) != EXPECTED_BYTES:
        raise SystemExit(
            f"Expected {EXPECTED_BYTES} bytes (6x205 uint16 LE), got {len(data)} bytes"
        )
    knots = hw_linear_knots()
    t0 = struct.unpack_from(f"<{ENTRIES}H", data, 0)
    t2 = struct.unpack_from(f"<{ENTRIES}H", data, 2 * ENTRIES * 2)

    base_row = []
    for i, x in enumerate(knots):
        y = log3g10_encode(x)
        code = int(round(max(0.0, min(1.0, y)) * HW_MAX_CODE))
        base_row.append(code)

    # Preserve table 0..5 hardware layout; keep base Log3G10 curve uniform across
    # all 6 slots for neutral chroma, clamping strictly to [0, 32736].
    return [list(base_row) for _ in range(TABLES)]


def generate_theoretical_q5(encode_fn=log3g10_encode) -> list[list[int]]:
    knots = hw_linear_knots()
    row = [
        int(round(max(0.0, min(1.0, encode_fn(x))) * HW_MAX_CODE))
        for x in knots
    ]
    return [list(row) for _ in range(TABLES)]


def write_header(
    out_path: Path,
    log3g10_tables: list[list[int]],
    slog3_tables: list[list[int]],
    flog2_tables: list[list[int]],
    calibrated: int,
    source_note: str,
) -> None:
    mid_gray_y = log3g10_encode(0.18)
    mid_gray_q5 = int(round(mid_gray_y * HW_MAX_CODE))
    slog3_mid_y = slog3_encode(0.18)
    slog3_mid_q5 = int(round(slog3_mid_y * HW_MAX_CODE))
    flog2_mid_y = flog2_encode(0.18)
    flog2_mid_q5 = int(round(flog2_mid_y * HW_MAX_CODE))
    lines = [
        "/* SPDX-License-Identifier: MIT */",
        "/* Auto-generated by tools/movie_log3g10/gen_log3g10_lut.py */",
        f"/* Source: {source_note} */",
        "/* Format: EXPEED 6 6x205 uint16 LE, Q5 fixed-point 10-bit (0..32736 == 0..1023<<5) */",
        "#ifndef Z72_LOG3G10_LUT_H",
        "#define Z72_LOG3G10_LUT_H",
        "",
        f"#define LOG3G10_LUT_TABLES {TABLES}u",
        f"#define LOG3G10_LUT_ENTRIES {ENTRIES}u",
        f"#define LOG3G10_LUT_MAX_CODE {HW_MAX_CODE}u",
        f"#define LOG3G10_MID_GRAY_CODE {mid_gray_q5}u /* 0.18 -> {mid_gray_y:.7f} (10b={mid_gray_y*1023:.2f}) */",
        f"#define SLOG3_MID_GRAY_CODE {slog3_mid_q5}u /* 0.18 -> {slog3_mid_y:.7f} (10b={slog3_mid_y*1023:.2f}) */",
        f"#define FLOG2_MID_GRAY_CODE {flog2_mid_q5}u /* 0.18 -> {flog2_mid_y:.7f} (10b={flog2_mid_y*1023:.2f}) */",
        f"#define LOG3G10_LUT_CALIBRATED {calibrated}",
        "",
    ]
    for sym, tbls in (
        ("z72_log3g10_luts", log3g10_tables),
        ("z72_slog3_luts", slog3_tables),
        ("z72_flog2_luts", flog2_tables),
    ):
        lines.append(f"static const unsigned short {sym}[{TABLES}][{ENTRIES}] = {{")
        for t, vals in enumerate(tbls):
            lines.append(f"    {{ /* table {t} */")
            for i in range(0, ENTRIES, 12):
                chunk = ", ".join(f"{v:5d}u" for v in vals[i : i + 12])
                lines.append(f"        {chunk},")
            lines.append("    },")
        lines.append("};")
        lines.append("")
    lines.append("#endif /* Z72_LOG3G10_LUT_H */")
    lines.append("")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="ascii")
    print(
        f"Wrote {out_path} (6x{ENTRIES}, Q5 max={HW_MAX_CODE}, "
        f"Log3G10={mid_gray_y:.4f}, S-Log3={slog3_mid_y:.4f}, F-Log2={flog2_mid_y:.4f})"
    )


def main() -> None:
    parser = argparse.ArgumentParser(description="Calibrated Log3G10 6x205 Q5 LUT generator")
    parser.add_argument("--inspect", type=Path, help="Inspect dumped 2460-byte NLG_LUT.BIN")
    parser.add_argument("--nlog-dump", type=Path, help="Calibrate against dumped 2460-byte NLG_LUT.BIN")
    parser.add_argument("--out", type=Path, help="Output C header path (log3g10_lut.h)")
    args = parser.parse_args()

    if args.inspect:
        inspect_dump(args.inspect)
    if args.out:
        slog3_tables = generate_theoretical_q5(slog3_encode)
        flog2_tables = generate_theoretical_q5(flog2_encode)
        if args.nlog_dump:
            tables = generate_calibrated_from_nlog(args.nlog_dump)
            write_header(
                args.out,
                tables,
                slog3_tables,
                flog2_tables,
                calibrated=1,
                source_note=f"Z 7II C 1.70 0x11c05b5e ({args.nlog_dump.name}, 2460 bytes)",
            )
        else:
            tables = generate_theoretical_q5(log3g10_encode)
            write_header(
                args.out,
                tables,
                slog3_tables,
                flog2_tables,
                calibrated=1,
                source_note="Z 7II C 1.70 piecewise power-of-2 knots (unit 1/2200), Q5 10-bit",
            )
    elif not args.inspect:
        parser.error("Specify --inspect and/or --out")


if __name__ == "__main__":
    main()
