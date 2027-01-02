#!/usr/bin/env python3
"""N-Gamut (BT.2020) <-> REDWideGamutRGB / S-Gamut3.Cine 3x3 matrix and .cube LUT helper.

Sources:
  - RED Digital Cinema White Paper 915-0187 Rev-C (REDWideGamutRGB and Log3G10)
    https://docs.red.com/955-0187/PDF/915-0187%20Rev-C%20%20%20RED%20OPS%2C%20White%20Paper%20on%20REDWideGamutRGB%20and%20Log3G10.pdf
  - Sony S-Gamut3.Cine / S-Log3 Technical Summary (D65 white point)
  - Nikon N-Gamut shares ITU-R BT.2020 primaries and D65 white point.

Usage:
  python gamut_matrix.py --verify
  python gamut_matrix.py --cube z72_ngamut_to_rwg_log3g10_65.cube --size 65
  python gamut_matrix.py --target sgamut3cine --cube z72_ngamut_to_sgamut3cine_slog3_65.cube --size 65
  python gamut_matrix.py --json
"""

import argparse
import json
import math
from pathlib import Path

# RED Log3G10 (Rev-C / v3)
LOG3G10_A = 0.224282
LOG3G10_B = 155.975327
LOG3G10_C = 0.01
LOG3G10_G = 15.1927

# Official RED 915-0187 Rev-C matrices (linear light, D65)
REC2020_TO_RWG = (
    (0.853263, 0.079695, 0.067042),
    (0.029375, 0.809195, 0.161430),
    (0.051575, 0.208097, 0.740329),
)

RWG_TO_REC2020 = (
    (1.180431, -0.094040, -0.086391),
    (-0.028017, 1.311442, -0.283425),
    (-0.074360, -0.362078, 1.436437),
)


# Sony S-Log3 constants
SLOG3_CUT_LIN = 0.01125
SLOG3_CUT_CODE = 171.2102946929


def _invert_3x3(m):
    a, b, c = m[0]
    d, e, f = m[1]
    g, h, i = m[2]
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    return (
        ((e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det),
        ((f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det),
        ((d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det),
    )


def _mat3_mul(a, b):
    return tuple(
        tuple(sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3))
        for i in range(3)
    )


def _rgb_to_xyz(r_xy, g_xy, b_xy, w_xy=(0.3127, 0.3290)):
    def xy_to_xyz(xy):
        x, y = xy
        return (x / y, 1.0, (1.0 - x - y) / y)

    m = tuple(zip(xy_to_xyz(r_xy), xy_to_xyz(g_xy), xy_to_xyz(b_xy)))
    w = xy_to_xyz(w_xy)
    inv_m = _invert_3x3(m)
    sr = inv_m[0][0] * w[0] + inv_m[0][1] * w[1] + inv_m[0][2] * w[2]
    sg = inv_m[1][0] * w[0] + inv_m[1][1] * w[1] + inv_m[1][2] * w[2]
    sb = inv_m[2][0] * w[0] + inv_m[2][1] * w[1] + inv_m[2][2] * w[2]
    return (
        (m[0][0] * sr, m[0][1] * sg, m[0][2] * sb),
        (m[1][0] * sr, m[1][1] * sg, m[1][2] * sb),
        (m[2][0] * sr, m[2][1] * sg, m[2][2] * sb),
    )


# ITU-R BT.2020 (N-Gamut) and Sony S-Gamut3.Cine primaries (D65)
_BT2020_XYZ = _rgb_to_xyz((0.708, 0.292), (0.170, 0.797), (0.131, 0.046))
_SGAMUT3CINE_XYZ = _rgb_to_xyz((0.766, 0.275), (0.225, 0.800), (0.089, -0.087))
REC2020_TO_SGAMUT3CINE = _mat3_mul(_invert_3x3(_SGAMUT3CINE_XYZ), _BT2020_XYZ)
SGAMUT3CINE_TO_REC2020 = _invert_3x3(REC2020_TO_SGAMUT3CINE)


def log3g10_encode(x: float) -> float:
    xc = x + LOG3G10_C
    if xc < 0.0:
        return xc * LOG3G10_G
    return LOG3G10_A * math.log10(xc * LOG3G10_B + 1.0)


def log3g10_decode(y: float) -> float:
    if y < 0.0:
        return (y / LOG3G10_G) - LOG3G10_C
    return ((10.0 ** (y / LOG3G10_A)) - 1.0) / LOG3G10_B - LOG3G10_C


def slog3_encode(x: float) -> float:
    if x >= SLOG3_CUT_LIN:
        y10 = 420.0 + math.log10((x + 0.01) / (0.18 + 0.01)) * 261.5
    else:
        y10 = (x * (SLOG3_CUT_CODE - 95.0) / SLOG3_CUT_LIN) + 95.0
    return y10 / 1023.0


def slog3_decode(y: float) -> float:
    y10 = y * 1023.0
    if y10 >= SLOG3_CUT_CODE:
        return (10.0 ** ((y10 - 420.0) / 261.5)) * (0.18 + 0.01) - 0.01
    return (y10 - 95.0) * SLOG3_CUT_LIN / (SLOG3_CUT_CODE - 95.0)


def mat3_mul_vec(m, v):
    return (
        m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2],
        m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2],
        m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2],
    )


def _verify_pair(name: str, fwd, inv) -> None:
    print(f"REC2020 (N-Gamut) -> {name} row sums (D65 check):")
    for i, row in enumerate(fwd):
        print(f"  row {i}: {sum(row):.6f}")
    print(f"Identity check ({name}_INV * {name}):")
    max_err = 0.0
    for i in range(3):
        row = []
        for j in range(3):
            val = sum(inv[i][k] * fwd[k][j] for k in range(3))
            err = abs(val - (1.0 if i == j else 0.0))
            max_err = max(max_err, err)
            row.append(f"{val: .6f}")
        print("  [" + ", ".join(row) + "]")
    print(f"Max identity error: {max_err:.6e}")


def verify() -> None:
    _verify_pair("REDWideGamutRGB", REC2020_TO_RWG, RWG_TO_REC2020)
    print(f"Log3G10(0.18) = {log3g10_encode(0.18):.7f} (expected 0.3333333)")
    print(f"Log3G10_inv(1/3) = {log3g10_decode(1.0/3.0):.7f} (expected 0.1800000)")
    _verify_pair("S-Gamut3.Cine", REC2020_TO_SGAMUT3CINE, SGAMUT3CINE_TO_REC2020)
    print(f"S-Log3(0.18) = {slog3_encode(0.18):.7f} (expected {420.0/1023.0:.7f})")
    print(f"S-Log3_inv(420/1023) = {slog3_decode(420.0/1023.0):.7f} (expected 0.1800000)")


def write_cube(out_path: Path, size: int = 65, target: str = "rwg") -> None:
    if target == "sgamut3cine":
        matrix = REC2020_TO_SGAMUT3CINE
        enc, dec = slog3_encode, slog3_decode
        header = [
            "# Z 7II S-Log3 / N-Gamut (BT.2020) -> S-Log3 / S-Gamut3.Cine",
            "# Matrix: BT.2020 -> Sony S-Gamut3.Cine (linear light, D65)",
            'TITLE "Z72_NGamut_to_SGamut3Cine_SLog3"',
        ]
    else:
        matrix = REC2020_TO_RWG
        enc, dec = log3g10_encode, log3g10_decode
        header = [
            "# Z 7II Log3G10 / N-Gamut (BT.2020) -> Log3G10 / REDWideGamutRGB",
            "# Matrix: RED 915-0187 Rev-C REC2020_TO_RWG (linear light, D65)",
            'TITLE "Z72_NGamut_to_RWG_Log3G10"',
        ]
    lines = [
        *header,
        f"LUT_3D_SIZE {size}",
        "DOMAIN_MIN 0.0 0.0 0.0",
        "DOMAIN_MAX 1.0 1.0 1.0",
        "",
    ]
    denom = float(size - 1)
    for bi in range(size):
        b_lin = dec(bi / denom)
        for gi in range(size):
            g_lin = dec(gi / denom)
            for ri in range(size):
                r_lin = dec(ri / denom)
                rr, gg, bb = mat3_mul_vec(matrix, (r_lin, g_lin, b_lin))
                ro = max(0.0, min(1.0, enc(rr)))
                go = max(0.0, min(1.0, enc(gg)))
                bo = max(0.0, min(1.0, enc(bb)))
                lines.append(f"{ro:.6f} {go:.6f} {bo:.6f}")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines) + "\n", encoding="ascii")
    print(f"Wrote {out_path} ({size}^3 = {size**3} entries)")


def main() -> None:
    parser = argparse.ArgumentParser(description="N-Gamut -> REDWideGamutRGB / S-Gamut3.Cine matrix & .cube LUT")
    parser.add_argument("--verify", action="store_true", help="Verify matrix row sums and inverse")
    parser.add_argument("--json", action="store_true", help="Print JSON constants for ztools")
    parser.add_argument("--target", choices=("rwg", "sgamut3cine"), default="rwg",
                        help="Target gamut/curve for --cube (default: rwg)")
    parser.add_argument("--cube", type=Path, help="Output 3D .cube LUT path")
    parser.add_argument("--size", type=int, default=65, help="3D LUT grid size (default 65)")
    args = parser.parse_args()

    if args.verify:
        verify()
    if args.json:
        payload = {
            "source_gamut": "Nikon N-Gamut (ITU-R BT.2020 primaries, D65)",
            "target_gamut": "REDWideGamutRGB (D65)",
            "transfer": "RED Log3G10 (Rev-C / v3)",
            "log3g10": {
                "a": LOG3G10_A,
                "b": LOG3G10_B,
                "c": LOG3G10_C,
                "g": LOG3G10_G,
            },
            "rec2020_to_rwg": [list(r) for r in REC2020_TO_RWG],
            "rwg_to_rec2020": [list(r) for r in RWG_TO_REC2020],
            "rec2020_to_sgamut3cine": [list(r) for r in REC2020_TO_SGAMUT3CINE],
            "sgamut3cine_to_rec2020": [list(r) for r in SGAMUT3CINE_TO_REC2020],
        }
        print(json.dumps(payload, indent=2))
    if args.cube:
        write_cube(args.cube, size=args.size, target=args.target)
    if not (args.verify or args.json or args.cube):
        parser.error("Specify --verify, --json, and/or --cube")


if __name__ == "__main__":
    main()
