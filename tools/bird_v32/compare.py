# SPDX-License-Identifier: MIT
"""Compare full frames with point-in-box scoring. No crop or ROI from labels."""
import argparse
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path

import cv2

from birdeye import predict, ROOT


def inside(point, boxes):
    if point is None:
        return False
    x, y = point[0] * 288, point[1] * 192
    return any(left <= x <= right and top <= y <= bottom
               for left, top, right, bottom in boxes)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("images", type=Path, help="Directory of originals named by photo ID")
    parser.add_argument("s4", type=Path, help="Compiled s4_frame executable")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    rows = []
    with tempfile.TemporaryDirectory() as temp:
        raw = Path(temp) / "frame.bin"
        for line in (ROOT / "frames.jsonl").read_text(encoding="utf8").splitlines():
            row = json.loads(line)
            src = args.images / str(row["photo"])
            if hashlib.sha256(src.read_bytes()).hexdigest() != row["sha256"]:
                raise ValueError(f"Unexpected file contents for {src}")
            bgr = cv2.imread(str(src))
            if bgr is None:
                raise ValueError(f"Cannot decode {src}")
            gray = cv2.cvtColor(bgr, cv2.COLOR_BGR2GRAY)
            raw.write_bytes(cv2.resize(gray, (384, 256), interpolation=cv2.INTER_AREA).tobytes())
            row["S4"] = json.loads(subprocess.check_output([str(args.s4.resolve()), str(raw)]))
            row["V32"] = predict(bgr)
            rows.append(row)
    args.output.write_text(json.dumps(rows, indent=2), encoding="utf8")
    scored = [r for r in rows if r["boxes"]]
    for name in ("S4", "V32"):
        total = sum(r[name] is not None for r in rows)
        emitted = sum(r[name] is not None for r in scored)
        hits = sum(inside(r[name], r["boxes"]) for r in scored)
        print(f"{name}  emitted {total}/{len(rows)}  annotated {emitted}/{len(scored)}  hits {hits}/{len(scored)}")


if __name__ == "__main__":
    main()
