# SPDX-License-Identifier: MIT
"""Full-frame V32 BirdEye inference. Coordinates are fractions of the input."""
import argparse
import json
import math
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parent
META = json.loads((ROOT / "v32_meta.json").read_text(encoding="utf8"))
WEIGHTS = (ROOT / "v32_weights.bin").read_bytes()
GATE, OBJECT, CLASS = -639895, 0, -65536


def forward(frame):
    """Run the quantized network on a 144 x 96 BGR frame."""
    pixels = np.rint(frame.astype(np.float64) * 127 / 127.5 - 127).astype(np.int64)
    cur = np.concatenate([pixels[y::2, x::2] for y in range(2) for x in range(2)], axis=2)
    outputs = []
    for layer in META["layers"]:
        cin, cout = layer["cin"], layer["cout"]
        bias = np.frombuffer(WEIGHTS, "<i4", cout, layer["b_off"]).astype(np.int64)
        offset = layer["w_off"]
        if layer["kind"] == 1:
            w = np.frombuffer(WEIGHTS, np.int8, cout * cin, offset).reshape(cout, cin)
            acc = np.einsum("hwc,oc->hwo", cur, w.astype(np.int64)) + bias
        else:
            w = np.frombuffer(WEIGHTS, np.int8, cout * 9, offset).reshape(cout, 3, 3)
            stride, dil = layer["stride"], layer["dilation"]
            h, width = layer["out_h"], layer["out_w"]
            padded = np.pad(cur, ((dil, dil), (dil, dil), (0, 0)))
            acc = np.broadcast_to(bias, (h, width, cout)).copy()
            for ky in range(3):
                for kx in range(3):
                    y, x = ky * dil, kx * dil
                    patch = padded[y:y+h*stride:stride, x:x+width*stride:stride]
                    acc += patch * w[:, ky, kx]
        value = acc * layer["m_fix"]
        if layer["skip_src"] >= 0:
            value += outputs[layer["skip_src"]] * layer["skip_m_fix"]
        cur = np.clip((value + (1 << 30)) >> 31, 0 if layer["relu6"] else -127, layer["hi"])
        outputs.append(cur)
    return cur.reshape(54, 9) * np.array(META["head_q16"], dtype=np.int64)


def axis(cell, delta, size, extent):
    # Match the discrete sigmoid and exponential tables in the INT8 evaluator.
    d = max(-128, min(128, int(delta) >> 12))
    s = max(-40, min(40, int(size) >> 12))
    center = 16 * (cell + round(65536 / (1 + math.exp(-d / 16))) / 65536)
    radius = round(4096 * math.exp(s / 16)) / 512
    return (max(0, center - radius) + min(extent, center + radius)) / (2 * extent)


def predict(bgr):
    head = forward(cv2.resize(bgr, (144, 96), interpolation=cv2.INTER_AREA))
    if int(head[:, 8].mean()) < GATE:
        return None
    obj, eye = head[:, 4], head[:, 7]
    valid = (obj >= OBJECT) & (eye >= CLASS) & (eye >= head[:, 5:7].max(axis=1))
    if not valid.any():
        return None
    idx = int(np.argmax(np.where(valid, obj + eye, -10**12)))
    x, y, w, h = head[idx, :4]
    return [axis(idx % 9, x, w, 144), axis(idx // 9, y, h, 96)]


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("images", nargs="+")
    for path in parser.parse_args().images:
        image = cv2.imread(path)
        if image is None:
            parser.error(f"Unreadable image {path}")
        print(json.dumps({"image": path, "point": predict(image)}))
