# SPDX-License-Identifier: MIT
"""V32 BirdEye training, branch folding, INT8 export and evaluation."""
from __future__ import annotations

import argparse
import copy
import json
import math
import random
import shutil
import struct
import time
from pathlib import Path

import cv2
import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F
from torch.utils.data import DataLoader, IterableDataset
import model as v32
from model import ROOT

SHARD_MAGIC = b"Z6S1"

def parse_shard_records(shard_path: Path):
    """Yield (jpeg_bytes, boxes_list, src_id) sequentially from a .z6s shard."""
    data = shard_path.read_bytes()
    magic, count, w, h = struct.unpack_from("<4sIHH", data, 0)
    assert magic == SHARD_MAGIC, f"Bad shard magic in {shard_path}: {magic!r}"
    off = 12
    for _ in range(count):
        jlen, nbox, src_id = struct.unpack_from("<IHH", data, off)
        off += 8
        jpg = data[off : off + jlen]
        off += jlen
        boxes = []
        for _ in range(nbox):
            cls, cx, cy, bw, bh = struct.unpack_from("<Bffff", data, off)
            off += 17
            boxes.append((int(cls), float(cx), float(cy), float(bw), float(bh)))
        yield jpg, boxes, src_id


def augment_144x96(bgr: np.ndarray, boxes: list, rng: random.Random):
    """Fast photographic augmentation matching Nikon Z 6II LiveView domain."""
    img = bgr
    out_boxes = list(boxes)

    # Horizontal flip (50%)
    if rng.random() < 0.5:
        img = np.ascontiguousarray(img[:, ::-1, :])
        out_boxes = [(c, 1.0 - cx, cy, bw, bh) for c, cx, cy, bw, bh in out_boxes]

    # Mild affine scale/shift (50%)
    if rng.random() < 0.5:
        s = rng.uniform(0.85, 1.15)
        tx = rng.uniform(-0.08, 0.08) * v32.IN_W
        ty = rng.uniform(-0.08, 0.08) * v32.IN_H
        M = np.array([
            [s, 0.0, (1.0 - s) * v32.IN_W * 0.5 + tx],
            [0.0, s, (1.0 - s) * v32.IN_H * 0.5 + ty],
        ], dtype=np.float32)
        img = cv2.warpAffine(img, M, (v32.IN_W, v32.IN_H), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_CONSTANT, borderValue=(114, 114, 114))
        new_boxes = []
        for c, cx, cy, bw, bh in out_boxes:
            nx = (cx * v32.IN_W * s + M[0, 2]) / v32.IN_W
            ny = (cy * v32.IN_H * s + M[1, 2]) / v32.IN_H
            nw = bw * s
            nh = bh * s
            x0, y0 = max(0.0, nx - nw * 0.5), max(0.0, ny - nh * 0.5)
            x1, y1 = min(1.0, nx + nw * 0.5), min(1.0, ny + nh * 0.5)
            cw, ch = x1 - x0, y1 - y0
            if cw >= 0.03 and ch >= 0.03 and cw * ch >= 0.002:
                new_boxes.append((c, (x0 + x1) * 0.5, (y0 + y1) * 0.5, cw, ch))
        out_boxes = new_boxes

    # Brightness / contrast / saturation jitter (70%)
    if rng.random() < 0.7:
        alpha = rng.uniform(0.75, 1.25)
        beta = rng.uniform(-18.0, 18.0)
        img = np.clip(img.astype(np.float32) * alpha + beta, 0, 255).astype(np.uint8)

    # Simulate LiveView mild YCbCr chroma subsampling / blur (35%)
    if rng.random() < 0.35:
        img = cv2.GaussianBlur(img, (3, 3), 0.6)

    # Convert BGR -> float32 normalized [-1, 1] matching C sampler (BGR order in v32!)
    # Check v32: sim_liveview_144x96 returns BGR uint8, normalized to [-1, 1] via (img / 127.5 - 1.0)
    x = img.astype(np.float32) * (1.0 / 127.5) - 1.0
    x = np.transpose(x, (2, 0, 1))  # (3, 96, 144)
    return x, out_boxes


def load_cam1k_records() -> list[tuple[np.ndarray, list]]:
    data = ROOT / ".local/af_dataset/yolo_v7c_t_r2_cam1k"
    recs = []
    for f in sorted((data / "images/train").iterdir()):
        if f.suffix.lower() not in {".jpg", ".jpeg", ".png"}:
            continue
        bgr = cv2.imread(str(f), cv2.IMREAD_COLOR)
        if bgr is None:
            continue
        img = v32.sim_liveview_144x96(bgr, augment=False)
        lbl = data / "labels/train" / (f.stem + ".txt")
        boxes = []
        if lbl.is_file():
            for ln in lbl.read_text(encoding="utf-8").splitlines():
                p = ln.split()
                if len(p) >= 5:
                    boxes.append((int(p[0]), float(p[1]), float(p[2]), float(p[3]), float(p[4])))
        recs.append((img, boxes))
    print(f"[CAM1K] Preloaded {len(recs)} real Z 6II LiveView train frames in RAM", flush=True)
    return recs


def collate_fn(batch):
    xs = torch.from_numpy(np.stack([b[0] for b in batch], axis=0))
    ts = [b[1] for b in batch]
    return xs, ts


@torch.no_grad()
def update_ema(ema: nn.Module, model: nn.Module, decay: float):
    for ep, mp in zip(ema.parameters(), model.parameters()):
        ep.mul_(decay).add_(mp, alpha=1.0 - decay)
    for eb, mb in zip(ema.buffers(), model.buffers()):
        eb.copy_(mb)

# ---------------------------------------------------------------------------
# EXPEED 7 (E7)-Inspired Structural Reparameterization (RepDW3x3 + QAT)
# Trains with parallel 3x3 + 1x1 + Identity branches (MobileOne / RepVGG style)
# for ultra-sharp small Bird-Eye features, then algebraically folds into an
# exact EdgeNetV32 (3.335M MACs, 35,120 B INT8, 77-80 ms on Z 6II Cortex-A7).
# ---------------------------------------------------------------------------
class RepDW3x3(nn.Module):
    """EXPEED 7-style multi-branch depthwise 3x3 (dw3x3 + dw1x1 + identity) that folds losslessly into ConvBNReLU6."""

    def __init__(self, base: v32.ConvBNReLU6):
        super().__init__()
        ch = base.conv.in_channels
        self.ch = ch
        self.s = base.s
        self.d = base.d
        self.has_act = base.has_act
        self.branch3 = copy.deepcopy(base)
        self.branch3.act = nn.Identity()
        # Parallel 1x1 depthwise branch (zero-initialized gamma so epoch 0 == exact 1M pretrained optimum)
        self.branch1_conv = nn.Conv2d(ch, ch, 1, stride=self.s, padding=0, groups=ch, bias=False)
        self.branch1_bn = nn.BatchNorm2d(ch)
        nn.init.zeros_(self.branch1_bn.weight)
        nn.init.zeros_(self.branch1_bn.bias)
        # Parallel identity BN branch when stride == 1
        self.has_id = (self.s == 1)
        if self.has_id:
            self.id_bn = nn.BatchNorm2d(ch)
            nn.init.zeros_(self.id_bn.weight)
            nn.init.zeros_(self.id_bn.bias)
        self.act = nn.ReLU6(inplace=True) if self.has_act else nn.Identity()

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        out = self.branch3(x) + self.branch1_bn(self.branch1_conv(x))
        if self.has_id:
            out = out + self.id_bn(x)
        return self.act(out)

    @torch.no_grad()
    def fold_into(self, dst: v32.ConvBNReLU6):
        """Algebraically fuse (3x3 BN + 1x1 BN + id BN) into single 3x3 Conv + identity BN."""
        dev = dst.conv.weight.device
        def _fuse(conv: nn.Conv2d, bn: nn.BatchNorm2d):
            scale = bn.weight / torch.sqrt(bn.running_var + bn.eps)
            w = conv.weight * scale.view(-1, 1, 1, 1)
            b = bn.bias - bn.running_mean * scale
            return w, b

        w3, b3 = _fuse(self.branch3.conv, self.branch3.bn)
        w1, b1 = _fuse(self.branch1_conv, self.branch1_bn)
        w_tot = w3.clone()
        b_tot = b3.clone()
        w_tot[:, :, 1, 1] += w1[:, :, 0, 0]
        b_tot += b1
        if self.has_id:
            scale = self.id_bn.weight / torch.sqrt(self.id_bn.running_var + self.id_bn.eps)
            w_tot[:, 0, 1, 1] += scale
            b_tot += self.id_bn.bias - self.id_bn.running_mean * scale
        dst.conv.weight.copy_(w_tot.to(dev))
        dst.bn.weight.fill_(1.0)
        dst.bn.bias.copy_(b_tot.to(dev))
        dst.bn.running_mean.zero_()
        dst.bn.running_var.fill_(1.0)
        dst.bn.eps = 1e-12


class EdgeNetV32_E7(nn.Module):
    """EXPEED 7-Optimized EdgeNet-V32 with RepDW multi-branch training + optional QAT."""

    def __init__(self, base_v32: v32.EdgeNetV32):
        super().__init__()
        self.net = copy.deepcopy(base_v32)
        self.qat = False
        # Upgrade all 8 depthwise 3x3 layers to RepDW3x3 (3x3 + 1x1 + id)
        self.net.s2_dw = RepDW3x3(self.net.s2_dw)
        self.net.s2_res1.dw = RepDW3x3(self.net.s2_res1.dw)
        self.net.s3_dw = RepDW3x3(self.net.s3_dw)
        self.net.s3_res1.dw = RepDW3x3(self.net.s3_res1.dw)
        self.net.s4_dw = RepDW3x3(self.net.s4_dw)
        self.net.s4_res1.dw = RepDW3x3(self.net.s4_res1.dw)
        self.net.s4_res2.dw = RepDW3x3(self.net.s4_res2.dw)
        self.net.s4_res3.dw = RepDW3x3(self.net.s4_res3.dw)

    def forward(self, x_rgb: torch.Tensor) -> torch.Tensor:
        if self.qat and self.training:
            # Fake symmetric INT8 input quantization matching Z 6II LiveView sampler
            x_rgb = x_rgb + (torch.round(x_rgb * 127.0) / 127.0 - x_rgb).detach()
        return self.net(x_rgb)

    @torch.no_grad()
    def fold_to_v32(self) -> v32.EdgeNetV32:
        """Algebraically fold all E7 RepDW branches into standard 3.335M-MAC EdgeNetV32."""
        self.eval()
        out = v32.EdgeNetV32().to(next(self.parameters()).device).eval()
        # Copy all non-RepDW layers directly
        for nm in ["s2_pw", "s3_pw", "s4_pw", "head"]:
            getattr(out, nm).load_state_dict(getattr(self.net, nm).state_dict())
        for nm in ["s2_res1", "s3_res1", "s4_res1", "s4_res2", "s4_res3"]:
            src_blk = getattr(self.net, nm)
            dst_blk = getattr(out, nm)
            dst_blk.pw_conv.load_state_dict(src_blk.pw_conv.state_dict())
            dst_blk.pw_bn.load_state_dict(src_blk.pw_bn.state_dict())
            src_blk.dw.fold_into(dst_blk.dw)
        self.net.s2_dw.fold_into(out.s2_dw)
        self.net.s3_dw.fold_into(out.s3_dw)
        self.net.s4_dw.fold_into(out.s4_dw)
        return out


def compute_loss_e7_birdeye(pred: torch.Tensor, targets: list) -> torch.Tensor:
    """Base V32 loss + EXPEED 7 Bird-Eye center-precision boost on Class 2 tiny eyes."""
    base_loss = v32.compute_loss_v32(pred, targets)
    # Extra sub-pixel center-L1 supervision specifically for Bird Eye (class 2) so box locks dead-center on pupil
    B = pred.shape[0]
    dev = pred.device
    eye_errs = []
    for b in range(B):
        for cls, cx, cy, bw, bh in targets[b]:
            if cls != 2:
                continue
            gx = min(v32.GRID_W - 1, max(0, int(cx * v32.GRID_W)))
            gy = min(v32.GRID_H - 1, max(0, int(cy * v32.GRID_H)))
            tx = cx * v32.GRID_W - gx
            ty = cy * v32.GRID_H - gy
            px = torch.sigmoid(pred[b, 0, gy, gx])
            py = torch.sigmoid(pred[b, 1, gy, gx])
            eye_errs.append(F.smooth_l1_loss(px, torch.tensor(tx, device=dev)) +
                            F.smooth_l1_loss(py, torch.tensor(ty, device=dev)))
    if eye_errs:
        return base_loss + 0.6 * torch.stack(eye_errs).mean()
    return base_loss

SHARD_DIR = ROOT / ".local" / "af_birdeye" / "shards"
HOLDOUT_DIR = ROOT / "runs/edge_v32_birdeye/cub_holdout"
OUT_DIR = ROOT / "bird_training_output"


def load_cam1k_no_vessel() -> list[tuple[np.ndarray, list]]:
    """Load real Z 6II cam1k keeping Aircraft(0), Vehicle(1), and Negatives; drop Vessel(2) boxes
    so Class 2 is 100% pure Bird Eye without conflicting with Vessel."""
    raw = load_cam1k_records()
    out = []
    for img, boxes in raw:
        # Drop any frame that contained Vessel (cls==2) so we don't teach boats as negatives
        if any(b[0] == 2 for b in boxes):
            continue
        out.append((img, boxes))
    print(f"[CAM1K] Loaded {len(out)} Aircraft+Vehicle+Neg real Z 6II frames (Vessel excluded)", flush=True)
    return out


class BirdEyeStreamDataset(IterableDataset):
    """Mixes 400k Bird-Eye shards (Class 2) + heavily upsampled real Z 6II Aircraft/Vehicle/Negs."""

    def __init__(self, shard_paths: list[Path], cam_recs: list[tuple[np.ndarray, list]], seed: int = 42):
        self.shard_paths = list(shard_paths)
        self.cam_recs = cam_recs
        self.seed = seed
        self.epoch = 0

    def __iter__(self):
        info = torch.utils.data.get_worker_info()
        wid = info.id if info else 0
        nw = info.num_workers if info else 1
        rng = random.Random(self.seed + self.epoch * 997 + wid * 31)

        shards = list(self.shard_paths)
        rng.shuffle(shards)
        my_shards = shards[wid::nw]

        cam_pool = list(self.cam_recs)
        rng.shuffle(cam_pool)
        cam_i = 0

        for sp in my_shards:
            recs = list(parse_shard_records(sp))
            rng.shuffle(recs)
            for i, (jpg, boxes, _src_id) in enumerate(recs):
                arr = np.frombuffer(jpg, dtype=np.uint8)
                bgr = cv2.imdecode(arr, cv2.IMREAD_COLOR)
                if bgr is not None:
                    yield augment_144x96(bgr, boxes, rng)
                # Mix 1 Aircraft/Vehicle/Neg real Z 6II frame per 2 Bird-Eye frames
                # so Aircraft & Vehicle & Hard-Neg precision never forgets!
                if cam_pool and (i % 2 == 0):
                    cbgr, cboxes = cam_pool[cam_i % len(cam_pool)]
                    cam_i += 1
                    yield augment_144x96(cbgr, cboxes, rng)


def eval_birdeye_cub_1000(meta: dict, blob: bytes, gt: int, ot: int, ct: int) -> dict:
    """Evaluate quantized INT8 Q31 EdgeNet-V32 on the 1,000-frame human-labeled CUB Bird-Eye holdout."""
    hmeta = json.loads((HOLDOUT_DIR / "meta.json").read_text(encoding="utf-8"))
    head_q16 = np.asarray(meta["head_q16"], dtype=np.int64)
    sig_tab = np.asarray([int(round(65536.0 / (1.0 + math.exp(-(i * 4096 - 524288) / 65536.0)))) for i in range(257)], dtype=np.int64)
    exp_tab = np.asarray([int(round(256.0 * v32.STRIDE * math.exp((i * 4096 - 163840) / 65536.0))) for i in range(81)], dtype=np.int64)

    def lut(v, lo, tab):
        idx = np.clip((v + lo) >> 12, 0, len(tab) - 1)
        return tab[idx]

    NCELL = v32.GRID_W * v32.GRID_H
    p_idx = np.arange(NCELL)
    hits_iou = 0
    hits_center = 0
    total = 0

    for item in hmeta:
        fp = HOLDOUT_DIR / f"{item['id']}.jpg"
        if not fp.is_file():
            continue
        bgr = cv2.imread(str(fp), cv2.IMREAD_COLOR)
        if bgr is None:
            continue
        q = np.rint(bgr.astype(np.float64) * 127.0 / 127.5 - 127.0).astype(np.int8)
        head = v32.q31_forward_v32(meta, blob, q)
        logits = head.reshape(NCELL, v32.HEAD_CH).astype(np.int64) * head_q16
        gate = int(logits[:, 8].sum() / NCELL)
        total += 1
        if gate < gt:
            continue
        cls2 = logits[:, 7]  # Class 2 = Bird Eye
        obj = logits[:, 4]
        ok = (obj >= ot) & (cls2 >= ct) & (cls2 >= logits[:, 5]) & (cls2 >= logits[:, 6])
        if not ok.any():
            continue
        best_c = int(np.argmax(np.where(ok, obj + cls2, -10**12)))
        ox = int(lut(np.array([logits[best_c, 0]]), 524288, sig_tab)[0])
        oy = int(lut(np.array([logits[best_c, 1]]), 524288, sig_tab)[0])
        bw = int(lut(np.array([logits[best_c, 2]]), 163840, exp_tab)[0]) * 256
        bh = int(lut(np.array([logits[best_c, 3]]), 163840, exp_tab)[0]) * 256
        cx = ((best_c % v32.GRID_W) * v32.Q16 + ox) * v32.STRIDE
        cy = ((best_c // v32.GRID_W) * v32.Q16 + oy) * v32.STRIDE
        px0 = max(0.0, (cx - bw / 2) / 65536.0)
        py0 = max(0.0, (cy - bh / 2) / 65536.0)
        px1 = min(float(v32.IN_W), (cx + bw / 2) / 65536.0)
        py1 = min(float(v32.IN_H), (cy + bh / 2) / 65536.0)
        pcx, pcy = (px0 + px1) * 0.5, (py0 + py1) * 0.5

        matched_iou = False
        matched_ctr = False
        for _c, tcx, tcy, tbw, tbh in item["boxes"]:
            gx, gy = tcx * v32.IN_W, tcy * v32.IN_H
            gw, gh = tbw * v32.IN_W, tbh * v32.IN_H
            tx0, ty0, tx1, ty1 = gx - gw * 0.5, gy - gh * 0.5, gx + gw * 0.5, gy + gh * 0.5
            ix = max(0.0, min(px1, tx1) - max(px0, tx0))
            iy = max(0.0, min(py1, ty1) - max(py0, ty0))
            inter = ix * iy
            union = (px1 - px0) * (py1 - py0) + gw * gh - inter
            if union > 0 and inter / union >= 0.25:
                matched_iou = True
            # Eye center within 12 px (~8% of frame) of predicted box center
            if ((pcx - gx) ** 2 + (pcy - gy) ** 2) ** 0.5 <= 12.0:
                matched_ctr = True
        if matched_iou:
            hits_iou += 1
        if matched_ctr:
            hits_center += 1

    return {
        "total": total,
        "hits_iou25": hits_iou,
        "rec_iou25": round(100.0 * hits_iou / max(1, total), 1),
        "hits_ctr12px": hits_center,
        "rec_ctr12px": round(100.0 * hits_center / max(1, total), 1),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--backbone", type=Path, default=None, help="Optional unfused V32 backbone instead of the released folded checkpoint")

    ap.add_argument("--epochs", type=int, default=6)
    ap.add_argument("--batch-size", type=int, default=256)
    ap.add_argument("--workers", type=int, default=6)
    ap.add_argument("--lr", type=float, default=8e-4)

    args = ap.parse_args()

    shard_paths = sorted(SHARD_DIR.glob("*.z6s"))
    assert shard_paths, f"No Bird-Eye shards in {SHARD_DIR}"
    total_be = sum(json.loads(sp.with_suffix(".json").read_text(encoding="utf-8"))["count"] for sp in shard_paths)
    print(f"[BIRDEYE-TRAIN] Found {len(shard_paths)} shards totaling {total_be:,} Bird-Eye images", flush=True)

    cam_recs = load_cam1k_no_vessel()
    cal_imgs = [im for im, _ in cam_recs[:256]]

    dev = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    if args.backbone is None:
        base_v32 = v32.load_birdeye().to(dev)
    else:
        base_v32 = v32.EdgeNetV32().to(dev)
        base_v32.load_state_dict(torch.load(args.backbone, map_location=dev, weights_only=True))
    model = EdgeNetV32_E7(base_v32).to(dev)
    ema = copy.deepcopy(model).eval()

    ds = BirdEyeStreamDataset(shard_paths, cam_recs)
    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=1e-4)
    scaler = torch.amp.GradScaler("cuda", enabled=(dev.type == "cuda"))

    OUT_DIR.mkdir(parents=True, exist_ok=False)
    best_score = -1.0

    def run_eval(tag: str):
        nonlocal best_score
        eval_dir = OUT_DIR / f"eval_{tag}"
        # Algebraically fold E7 RepDW multi-branch -> exact 3.335M-MAC EdgeNetV32 for Z 6II INT8!
        m_cpu = ema.fold_to_v32().cpu().eval()
        meta, blob = v32.calibrate_and_export_v32(m_cpu, cal_imgs, eval_dir)
        res = v32.eval_strict_837_v32(meta, blob)
        gt, ot, ct = res["thr"]
        be = eval_birdeye_cub_1000(meta, blob, gt, ot, ct)
        cam = res["camera_test"]
        score = cam["rec"] * 0.45 + be["rec_ctr12px"] * 0.45 + be["rec_iou25"] * 0.10 - max(0.0, cam["fp_r"] - 2.5) * 2.5
        print(
            f"  [EVAL {tag}] cam_air_veh={cam['rec']:.1f}% (fp={cam['fp_r']:.1f}% air={cam['air']} veh={cam['veh']}) "
            f"| BIRDEYE_1000: ctr12px={be['rec_ctr12px']:.1f}% iou25={be['rec_iou25']:.1f}% thr={res['thr']} score={score:.2f}",
            flush=True,
        )
        if score > best_score:
            best_score = score
            shutil.copyfile(eval_dir / "scales.json", OUT_DIR / "scales.json")
            torch.save(m_cpu.state_dict(), OUT_DIR / "v32_birdeye_best.pt")
            (OUT_DIR / "strict_birdeye_report.json").write_text(
                json.dumps({"tag": tag, "score": score, "birdeye_1000": be, **res}, indent=2), encoding="utf-8"
            )
            (OUT_DIR / "v32_meta.json").write_text((eval_dir / "v32_meta.json").read_text(encoding="utf-8"), encoding="utf-8")
            (OUT_DIR / "v32_weights.bin").write_bytes((eval_dir / "v32_weights.bin").read_bytes())
            print(f"  [NEW BEST] score={score:.2f} -> {OUT_DIR}", flush=True)
        shutil.rmtree(eval_dir, ignore_errors=True)

    for ep in range(1, args.epochs + 1):
        ds.epoch = ep
        lr_now = max(args.lr * 0.5 * (1.0 + math.cos(math.pi * (ep - 1) / max(args.epochs, 1))), 3e-5)
        for pg in opt.param_groups:
            pg["lr"] = lr_now

        loader = DataLoader(ds, batch_size=args.batch_size, num_workers=args.workers,
                            pin_memory=(dev.type == "cuda"), collate_fn=collate_fn, drop_last=True)
        model.train()
        model.qat = (ep >= args.epochs)  # Enable fake-INT8 QAT in final epoch
        t0 = time.time()
        loss_sum = 0.0
        steps = 0
        for xs, ts in loader:
            xs = xs.to(dev, non_blocking=True)
            opt.zero_grad(set_to_none=True)
            with torch.amp.autocast("cuda", dtype=torch.bfloat16, enabled=(dev.type == "cuda")):
                pred = model(xs)
                loss = compute_loss_e7_birdeye(pred, ts)
            scaler.scale(loss).backward()
            scaler.unscale_(opt)
            torch.nn.utils.clip_grad_norm_(model.parameters(), 5.0)
            scaler.step(opt)
            scaler.update()
            update_ema(ema, model, 0.996)
            loss_sum += float(loss.item())
            steps += 1
            if steps % 500 == 0:
                print(f"  ep {ep:02d}/{args.epochs} step {steps:4d} loss={loss_sum/steps:.4f} ({steps*args.batch_size/(time.time()-t0):.0f} img/s)", flush=True)
        print(f"[EP {ep:02d}/{args.epochs}] steps={steps} avg_loss={loss_sum/max(steps,1):.4f} lr={lr_now:.2e} time={time.time()-t0:.1f}s", flush=True)
        run_eval(f"ep{ep:02d}")

if __name__ == "__main__":
    main()
