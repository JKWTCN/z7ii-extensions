# SPDX-License-Identifier: MIT
from __future__ import annotations

import hashlib
import json
import math
import os
import random
import re
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import cv2
import numpy as np
from PIL import Image
import torch
import torch.nn as nn
import torch.nn.functional as F

ROOT = Path(os.environ.get("BIRDEYE_DATA", "data")).resolve()
MODES = {"aircraft": 0, "vehicle": 1, "vessel": 2}
Q16 = 65536


class ConvBNReLU6(nn.Module):
    def __init__(self, cin, cout, k=3, s=1, d=1, groups=1, act=True):
        super().__init__()
        self.conv = nn.Conv2d(cin, cout, k, s, padding=d * (k // 2),
                              dilation=d, groups=groups, bias=False)
        self.bn = nn.BatchNorm2d(cout)
        self.act = nn.ReLU6(inplace=True) if act else nn.Identity()
        self.k, self.s, self.d, self.groups, self.has_act = k, s, d, groups, act

    def forward(self, x):
        return self.act(self.bn(self.conv(x)))


class ResDWBlock(nn.Module):
    """Depthwise 3x3 (d=1 or d=2) + Pointwise 1x1 + Residual Skip (ReLU6 after add)."""
    def __init__(self, ch, d=1):
        super().__init__()
        self.dw = ConvBNReLU6(ch, ch, k=3, s=1, d=d, groups=ch, act=True)
        self.pw_conv = nn.Conv2d(ch, ch, 1, 1, 0, bias=False)
        self.pw_bn = nn.BatchNorm2d(ch)
        self.act = nn.ReLU6(inplace=True)
        self.d = d

    def forward(self, x):
        h = self.dw(x)
        h = self.pw_bn(self.pw_conv(h))
        return self.act(h + x)


def ciou_loss_xywh(pred_xywh: torch.Tensor, tgt_xywh: torch.Tensor):
    """pred_xywh, tgt_xywh: (N, 4) [cx, cy, w, h] -> returns (ciou_loss (N,), iou (N,))."""
    px, py, pw, ph = pred_xywh.unbind(-1)
    tx, ty, tw, th = tgt_xywh.unbind(-1)
    px0, py0, px1, py1 = px - pw / 2, py - ph / 2, px + pw / 2, py + ph / 2
    tx0, ty0, tx1, ty1 = tx - tw / 2, ty - th / 2, tx + tw / 2, ty + th / 2

    ix = (torch.minimum(px1, tx1) - torch.maximum(px0, tx0)).clamp(min=0)
    iy = (torch.minimum(py1, ty1) - torch.maximum(py0, ty0)).clamp(min=0)
    inter = ix * iy
    union = (pw * ph + tw * th - inter).clamp(min=1e-6)
    iou = inter / union

    cw = (torch.maximum(px1, tx1) - torch.minimum(px0, tx0)).clamp(min=1e-6)
    ch = (torch.maximum(py1, ty1) - torch.minimum(py0, ty0)).clamp(min=1e-6)
    c2 = cw * cw + ch * ch
    rho2 = (px - tx) ** 2 + (py - ty) ** 2

    v = (4.0 / (math.pi ** 2)) * (torch.atan(tw / th.clamp(min=1e-6)) -
                                  torch.atan(pw / ph.clamp(min=1e-6))) ** 2
    with torch.no_grad():
        alpha = v / (1.0 - iou + v + 1e-6)
    ciou = iou - (rho2 / c2 + alpha * v)
    return 1.0 - ciou, iou.detach()


CLASS_WEIGHTS = (1.4, 1.0, 1.8)  # aircraft, vehicle, bird eye during fine-tuning


def fold_conv_bn(conv: nn.Conv2d, bn: nn.BatchNorm2d):
    w = conv.weight.detach().float()
    gamma = bn.weight.detach().float()
    beta = bn.bias.detach().float()
    mean = bn.running_mean.detach().float()
    var = bn.running_var.detach().float()
    inv = gamma / torch.sqrt(var + bn.eps)
    wf = w * inv.view(-1, 1, 1, 1)
    bf = beta - mean * inv
    return wf.numpy(), bf.numpy()

IN_W, IN_H = 144, 96
FOCUS_W, FOCUS_H = IN_W // 2, IN_H // 2  # 72, 48
STRIDE = 16
GRID_W, GRID_H = IN_W // STRIDE, IN_H // STRIDE  # 9, 6
HEAD_CH = 9


def focus_pack_np(img: np.ndarray) -> np.ndarray:
    """(96, 144, 3) -> (48, 72, 12): [TL_BGR, TR_BGR, BL_BGR, BR_BGR] per 2x2 cell."""
    tl = img[0::2, 0::2, :]
    tr = img[0::2, 1::2, :]
    bl = img[1::2, 0::2, :]
    br = img[1::2, 1::2, :]
    return np.concatenate([tl, tr, bl, br], axis=-1)


def focus_pack_torch(x: torch.Tensor) -> torch.Tensor:
    """(B, 3, 96, 144) -> (B, 12, 48, 72)."""
    return torch.cat([x[:, :, 0::2, 0::2], x[:, :, 0::2, 1::2],
                      x[:, :, 1::2, 0::2], x[:, :, 1::2, 1::2]], dim=1)


class EdgeNetV32(nn.Module):
    def __init__(self, ch=(24, 48, 80)):
        super().__init__()
        c2, c3, c4 = ch
        self.ch = list(ch)
        # Input is already Focus-packed: (B, 12, 48, 72)
        self.s2_dw = ConvBNReLU6(12, 12, k=3, s=2, d=1, groups=12, act=True)
        self.s2_pw = ConvBNReLU6(12, c2, k=1, s=1, d=1, groups=1, act=True)
        self.s2_res1 = ResDWBlock(c2, d=1)
        self.s3_dw = ConvBNReLU6(c2, c2, k=3, s=2, d=1, groups=c2, act=True)
        self.s3_pw = ConvBNReLU6(c2, c3, k=1, s=1, d=1, groups=1, act=True)
        self.s3_res1 = ResDWBlock(c3, d=1)
        self.s4_dw = ConvBNReLU6(c3, c3, k=3, s=2, d=1, groups=c3, act=True)
        self.s4_pw = ConvBNReLU6(c3, c4, k=1, s=1, d=1, groups=1, act=True)
        self.s4_res1 = ResDWBlock(c4, d=1)
        self.s4_res2 = ResDWBlock(c4, d=2)
        self.s4_res3 = ResDWBlock(c4, d=1)
        self.head = ConvBNReLU6(c4, HEAD_CH, k=1, s=1, d=1, groups=1, act=False)

    def forward(self, x_rgb):
        x = focus_pack_torch(x_rgb)
        x = self.s2_pw(self.s2_dw(x))
        x = self.s2_res1(x)
        x = self.s3_pw(self.s3_dw(x))
        x = self.s3_res1(x)
        x = self.s4_pw(self.s4_dw(x))
        x = self.s4_res1(x)
        x = self.s4_res2(x)
        x = self.s4_res3(x)
        return self.head(x)

    def iter_ops(self):
        # kind: 0=dw3x3, 1=pw1x1 (zero Conv3x3 needed!)
        return [
            ("s2_dw",    0, self.s2_dw.conv,      self.s2_dw.bn,      True,  1, 2, -1),
            ("s2_pw",    1, self.s2_pw.conv,      self.s2_pw.bn,      True,  1, 1, -1),
            ("s2_r1_dw", 0, self.s2_res1.dw.conv, self.s2_res1.dw.bn, True,  1, 1, -1),
            ("s2_r1_pw", 1, self.s2_res1.pw_conv, self.s2_res1.pw_bn, True,  1, 1,  1),
            ("s3_dw",    0, self.s3_dw.conv,      self.s3_dw.bn,      True,  1, 2, -1),
            ("s3_pw",    1, self.s3_pw.conv,      self.s3_pw.bn,      True,  1, 1, -1),
            ("s3_r1_dw", 0, self.s3_res1.dw.conv, self.s3_res1.dw.bn, True,  1, 1, -1),
            ("s3_r1_pw", 1, self.s3_res1.pw_conv, self.s3_res1.pw_bn, True,  1, 1,  5),
            ("s4_dw",    0, self.s4_dw.conv,      self.s4_dw.bn,      True,  1, 2, -1),
            ("s4_pw",    1, self.s4_pw.conv,      self.s4_pw.bn,      True,  1, 1, -1),
            ("s4_r1_dw", 0, self.s4_res1.dw.conv, self.s4_res1.dw.bn, True,  1, 1, -1),
            ("s4_r1_pw", 1, self.s4_res1.pw_conv, self.s4_res1.pw_bn, True,  1, 1,  9),
            ("s4_r2_dw", 0, self.s4_res2.dw.conv, self.s4_res2.dw.bn, True,  2, 1, -1),
            ("s4_r2_pw", 1, self.s4_res2.pw_conv, self.s4_res2.pw_bn, True,  1, 1, 11),
            ("s4_r3_dw", 0, self.s4_res3.dw.conv, self.s4_res3.dw.bn, True,  1, 1, -1),
            ("s4_r3_pw", 1, self.s4_res3.pw_conv, self.s4_res3.pw_bn, True,  1, 1, 13),
            ("head",     1, self.head.conv,       self.head.bn,       False, 1, 1, -1),
        ]


def sim_liveview_144x96(bgr: np.ndarray, augment: bool = False) -> np.ndarray:
    lv = cv2.resize(bgr, (176, 118), interpolation=cv2.INTER_AREA)
    if augment and random.random() < 0.7:
        yuv = cv2.cvtColor(lv, cv2.COLOR_BGR2YUV)
        u = cv2.resize(cv2.resize(yuv[:, :, 1], (88, 59), interpolation=cv2.INTER_AREA),
                       (176, 118), interpolation=cv2.INTER_NEAREST)
        v = cv2.resize(cv2.resize(yuv[:, :, 2], (88, 59), interpolation=cv2.INTER_AREA),
                       (176, 118), interpolation=cv2.INTER_NEAREST)
        yuv[:, :, 1] = u
        yuv[:, :, 2] = v
        lv = cv2.cvtColor(yuv, cv2.COLOR_YUV2BGR)
    ys = (np.arange(IN_H) * 118) // IN_H
    xs = (np.arange(IN_W) * 176) // IN_W
    return lv[ys[:, None], xs]


def decode_boxes_144(pred: torch.Tensor):
    B, _, H, W = pred.shape
    gy, gx = torch.meshgrid(
        torch.arange(H, device=pred.device, dtype=pred.dtype),
        torch.arange(W, device=pred.device, dtype=pred.dtype),
        indexing="ij",
    )
    cx = (gx[None, None] + torch.sigmoid(pred[:, 0:1])) * STRIDE
    cy = (gy[None, None] + torch.sigmoid(pred[:, 1:2])) * STRIDE
    bw = torch.exp(pred[:, 2:3].clamp(-2.5, 2.5)) * STRIDE
    bh = torch.exp(pred[:, 3:4].clamp(-2.5, 2.5)) * STRIDE
    return torch.cat([cx, cy, bw, bh], 1), pred[:, 4], pred[:, 5:8], pred[:, 8]


def compute_loss_v32(pred: torch.Tensor, targets, teacher_pred: torch.Tensor | None = None):
    B, _, H, W = pred.shape
    boxes, obj, cls_lg, fg = decode_boxes_144(pred)
    dev = pred.device
    input_w, input_h = W * STRIDE, H * STRIDE

    # Labels arrive as Python lists. Build the grid on the CPU to avoid
    # synchronizing with CUDA for each cell assignment.
    pos_mask = np.zeros((B, H, W), dtype=np.bool_)
    tgt_box = np.zeros((B, H, W, 4), dtype=np.float32)
    tgt_cls = np.zeros((B, H, W, 3), dtype=np.float32)
    tgt_w = np.ones((B, H, W), dtype=np.float32)

    for b, tg in enumerate(targets):
        if not tg:
            continue
        order = sorted(range(len(tg)), key=lambda k: -tg[k][3] * tg[k][4])
        for k in order:
            c, cx, cy, bw, bh = tg[k]
            px, py = cx * input_w, cy * input_h
            pw, ph = max(bw * input_w, 4.0), max(bh * input_h, 4.0)
            gxi = min(max(int(px // STRIDE), 0), W - 1)
            gyi = min(max(int(py // STRIDE), 0), H - 1)
            cw = CLASS_WEIGHTS[int(c)]
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    yy, xx = gyi + dy, gxi + dx
                    if not (0 <= yy < H and 0 <= xx < W) or pos_mask[b, yy, xx]:
                        continue
                    if dy != 0 or dx != 0:
                        ncx, ncy = (xx + 0.5) * STRIDE, (yy + 0.5) * STRIDE
                        if abs(ncx - px) > 0.85 * STRIDE or abs(ncy - py) > 0.85 * STRIDE:
                            continue
                    pos_mask[b, yy, xx] = True
                    tgt_box[b, yy, xx] = (px, py, pw, ph)
                    tgt_cls[b, yy, xx, int(c)] = 1.0
                    tgt_w[b, yy, xx] = cw if (dy == 0 and dx == 0) else 0.7 * cw

    pos_mask = torch.from_numpy(pos_mask).to(dev)
    tgt_box = torch.from_numpy(tgt_box).to(dev)
    tgt_cls = torch.from_numpy(tgt_cls).to(dev)
    tgt_w = torch.from_numpy(tgt_w).to(dev)
    pred_b = boxes.permute(0, 2, 3, 1)[pos_mask]
    targ_b = tgt_box[pos_mask]
    w_pos = tgt_w[pos_mask]

    if len(targ_b):
        ciou_l, iou = ciou_loss_xywh(pred_b, targ_b)
        loss_box = (ciou_l * w_pos).mean()
        q_target = (0.35 + 0.65 * iou).clamp(0.0, 1.0)
        loss_obj_pos = (F.binary_cross_entropy_with_logits(
            obj[pos_mask], q_target, reduction="none") * w_pos).mean()
        loss_cls_pos = (F.binary_cross_entropy_with_logits(
            cls_lg.permute(0, 2, 3, 1)[pos_mask], tgt_cls[pos_mask],
            reduction="none").mean(dim=-1) * w_pos).mean()
    else:
        loss_box = loss_obj_pos = loss_cls_pos = pred.new_zeros(())

    neg_obj = obj[~pos_mask]
    k_neg = min(neg_obj.numel(), max(B * 2, 6 * len(targ_b)))
    loss_obj_neg = F.softplus(neg_obj.topk(k_neg).values).mean() if k_neg else pred.new_zeros(())

    neg_cls = cls_lg.permute(0, 2, 3, 1)[~pos_mask]
    k_cneg = min(neg_cls.shape[0], max(B * 2, 4 * len(targ_b)))
    loss_cls_neg = F.softplus(neg_cls.topk(k_cneg, dim=0).values).mean() if k_cneg else pred.new_zeros(())

    pos_frames = pos_mask.flatten(1).any(dim=1)
    if pos_frames.any():
        best_p = obj.masked_fill(~pos_mask, -1e4).flatten(1).amax(dim=1)
        best_n = obj.masked_fill(pos_mask, -1e4).flatten(1).amax(dim=1)
        loss_rank = F.softplus(best_n[pos_frames] - best_p[pos_frames] + 1.2).mean()
    else:
        loss_rank = pred.new_zeros(())

    fg_mean = fg.flatten(1).mean(dim=1)
    fg_t = torch.tensor([1.0 if len(t) > 0 else 0.0 for t in targets], device=dev)
    loss_fg = F.binary_cross_entropy_with_logits(fg_mean, fg_t)

    loss_kd = pred.new_zeros(())
    if teacher_pred is not None:
        # Interpolate teacher (B, 9, 7, 10) -> (B, 9, 6, 9) and distill obj+cls+fg
        tp = F.interpolate(teacher_pred, size=(H, W), mode="bilinear", align_corners=False)
        loss_kd = (F.mse_loss(torch.sigmoid(obj), torch.sigmoid(tp[:, 4])) +
                   F.mse_loss(torch.sigmoid(cls_lg), torch.sigmoid(tp[:, 5:8])) +
                   F.mse_loss(torch.sigmoid(fg_mean), torch.sigmoid(tp[:, 8].flatten(1).mean(dim=1))))

    total = (2.5 * loss_box +
             1.2 * (loss_obj_pos + loss_obj_neg) +
             1.0 * (loss_cls_pos + 0.6 * loss_cls_neg) +
             0.5 * loss_rank +
             0.8 * loss_fg +
             1.5 * loss_kd)
    return total


@torch.no_grad()
def calibrate_and_export_v32(model: EdgeNetV32, cal_imgs: list[np.ndarray], out_dir: Path):
    model.eval()
    ops = model.iter_ops()
    peaks = [1e-6] * len(ops)
    head_ch_peaks = np.full(HEAD_CH, 1e-6, dtype=np.float64)

    xs = torch.stack([torch.from_numpy(im.astype(np.float32) / 127.5 - 1.0).permute(2, 0, 1)
                      for im in cal_imgs], 0)
    for s0 in range(0, len(xs), 32):
        xb = focus_pack_torch(xs[s0:s0 + 32])
        outs = []
        cur = xb
        for idx, (name, kind, conv, bn, relu6, dil, st, skip_src) in enumerate(ops):
            h = bn(conv(cur))
            if skip_src >= 0:
                h = h + outs[skip_src]
            if relu6:
                h = F.relu6(h)
            outs.append(h)
            cur = h
            p = float(h.abs().max())
            if p > peaks[idx]:
                peaks[idx] = p
            if idx == len(ops) - 1:
                cp = h.abs().amax(dim=(0, 2, 3)).numpy()
                head_ch_peaks = np.maximum(head_ch_peaks, cp)

    act_scales = [max(min(6.0, peaks[i]) if ops[i][4] else peaks[i], 1e-4) / 127.0
                  for i in range(len(ops))]
    head_scales = (np.maximum(head_ch_peaks, 1e-4) / 127.0).astype(np.float64)

    export_v32_scales = {"act": act_scales, "head": head_scales.tolist()}
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "scales.json").write_text(json.dumps(export_v32_scales, indent=2), encoding="utf8")
    return export_v32(model, export_v32_scales, out_dir)


@torch.no_grad()
def export_v32(model, scales, out_dir):
    model.eval()
    ops = model.iter_ops()
    act_scales = scales["act"]
    head_scales = np.asarray(scales["head"], dtype=np.float64)
    layers_meta = []
    blob = bytearray()
    H, W = FOCUS_H, FOCUS_W
    layer_out_scale = []
    a_prev = 1.0 / 127.0
    total_macs = 0

    for idx, (name, kind, conv, bn, relu6, dil, st, skip_src) in enumerate(ops):
        wf, bf = fold_conv_bn(conv, bn)
        cout = wf.shape[0]
        cin = conv.in_channels
        Ho = (H + st - 1) // st if st > 1 else H
        Wo = (W + st - 1) // st if st > 1 else W

        a_out = act_scales[idx]
        if idx == len(ops) - 1:
            gain = a_out / head_scales
            wf = wf * gain[:, None, None, None]
            bf = bf * gain

        w_scale = max(float(np.abs(wf).max()), 1e-6) / 127.0
        w_i8 = np.clip(np.rint(wf / w_scale), -127, 127).astype(np.int8)
        b_i32 = np.rint(bf / (w_scale * a_prev)).astype(np.int32)
        m_fix = int(round(((w_scale * a_prev) / a_out) * (1 << 31)))
        skip_m_fix = int(round((layer_out_scale[skip_src] / a_out) * (1 << 31))) if skip_src >= 0 else 0
        hi = min(127, int(round(6.0 / a_out))) if relu6 else 127

        if kind == 0:
            w_flat = w_i8.reshape(cout, 9)
            total_macs += Ho * Wo * cout * 9
        else:
            w_flat = w_i8.reshape(cout, cin)
            total_macs += Ho * Wo * cin * cout

        w_off = len(blob)
        blob.extend(w_flat.tobytes())
        while len(blob) % 4:
            blob.append(0)
        b_off = len(blob)
        blob.extend(b_i32.astype("<i4").tobytes())

        layers_meta.append({
            "idx": idx, "name": name, "kind": kind, "cin": cin, "cout": cout,
            "k": 3 if kind == 0 else 1, "stride": st, "dilation": dil, "relu6": int(relu6),
            "skip_src": skip_src, "w_off": w_off, "b_off": b_off,
            "m_fix": m_fix, "skip_m_fix": skip_m_fix, "hi": hi,
            "in_h": H, "in_w": W, "out_h": Ho, "out_w": Wo,
        })
        layer_out_scale.append(a_out)
        a_prev = a_out
        H, W = Ho, Wo

    meta = {
        "arch": "EdgeNetV32_Focus",
        "in_w": IN_W, "in_h": IN_H, "focus_w": FOCUS_W, "focus_h": FOCUS_H,
        "grid_w": GRID_W, "grid_h": GRID_H, "stride": STRIDE,
        "channels": model.ch, "total_macs": total_macs, "weight_bytes": len(blob),
        "head_q16": [int(round(float(s) * Q16)) for s in head_scales],
        "layers": layers_meta,
    }
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "v32_weights.bin").write_bytes(bytes(blob))
    (out_dir / "v32_meta.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")
    return meta, bytes(blob)


def q31_forward_v32(meta: dict, blob: bytes, img_i8: np.ndarray) -> np.ndarray:
    """img_i8: (96, 144, 3) int8 -> focus (48, 72, 12) -> head (6, 9, 9) int8."""
    outs = []
    cur = focus_pack_np(img_i8).astype(np.int64)
    for g in meta["layers"]:
        kind, cin, cout = g["kind"], g["cin"], g["cout"]
        st, dil, hi = g["stride"], g["dilation"], g["hi"]
        lo = 0 if g["relu6"] else -127
        m_fix, skip_src, skip_m_fix = g["m_fix"], g["skip_src"], g["skip_m_fix"]
        H, W, Ho, Wo = g["in_h"], g["in_w"], g["out_h"], g["out_w"]
        b = np.frombuffer(blob, dtype="<i4", count=cout, offset=g["b_off"]).astype(np.int64)
        if kind == 1:
            w = np.frombuffer(blob, dtype=np.int8, count=cout * cin, offset=g["w_off"]).reshape(cout, cin).astype(np.int64)
            acc = np.einsum("hwc,oc->hwo", cur, w) + b[None, None, :]
        else:
            w = np.frombuffer(blob, dtype=np.int8, count=cout * 9, offset=g["w_off"]).reshape(cout, 3, 3).astype(np.int64)
            pad = dil
            xp = np.zeros((H + 2 * pad, W + 2 * pad, cin), dtype=np.int64)
            xp[pad:pad + H, pad:pad + W] = cur
            acc = np.broadcast_to(b[None, None, :], (Ho, Wo, cout)).copy()
            for ky in range(3):
                for kx in range(3):
                    ys, xs = ky * dil, kx * dil
                    sl = xp[ys:ys + st * (Ho - 1) + 1:st, xs:xs + st * (Wo - 1) + 1:st, :]
                    acc += sl * w[:, ky, kx][None, None, :]
        if skip_src >= 0:
            val = (acc * m_fix + outs[skip_src].astype(np.int64) * skip_m_fix + (1 << 30)) >> 31
        else:
            val = (acc * m_fix + (1 << 30)) >> 31
        y = np.clip(val, lo, hi).astype(np.int8)
        outs.append(y)
        cur = y
    return cur


def eval_strict_837_v32(meta: dict, blob: bytes):
    sig_tab = np.asarray([int(round(65536.0 / (1.0 + math.exp(-(i * 4096 - 524288) / 65536.0))))
                          for i in range(257)], dtype=np.int64)
    exp_tab = np.asarray([int(round(256.0 * STRIDE * math.exp((i * 4096 - 163840) / 65536.0)))
                          for i in range(81)], dtype=np.int64)

    def lut(logits, offset, tab):
        p = np.clip(logits + offset, 0, (len(tab) - 1) * 4096)
        i = np.minimum(p >> 12, len(tab) - 2)
        return tab[i] + ((tab[i + 1] - tab[i]) * (p - i * 4096) >> 12)

    ref = ROOT / ".local/af_real/ref_honest_holdout_clean.jsonl"
    records = []
    for line in ref.read_text(encoding="utf-8").splitlines():
        row = json.loads(line)
        file = ROOT / row["file"]
        match = re.search(r"(\d+)$", file.stem)
        block = int(match[1]) // 32 if match else file.stem
        group = f"{file.parent.name}/{block}"
        split = "calibration" if hashlib.sha256(group.encode()).digest()[0] < 85 else "camera_test"
        boxes = [(MODES[row["tier"]], *row["bbox"])] if row["tier"] else []
        records.append((file, split, boxes))
    data = ROOT / ".local/af_dataset/yolo_v7c_t_r2_cam1k"
    for file in sorted((data / "images/val").iterdir()):
        if file.suffix.lower() not in {".jpg", ".jpeg", ".png"}:
            continue
        label = data / "labels/val" / (file.stem + ".txt")
        boxes = []
        for ln in (label.read_text().splitlines() if label.is_file() else ()):
            c, x, y, w, h = map(float, ln.split()[:5])
            boxes.append((int(c), x - w / 2, y - h / 2, w, h))
        records.append((file, "web_test", boxes))

    def prep(rec):
        file, split, boxes = rec
        bgr = cv2.imread(str(file), cv2.IMREAD_REDUCED_COLOR_4)
        with Image.open(file) as orig:
            w, h = orig.size
            if orig.getexif().get(274) in {5, 6, 7, 8}:
                w, h = h, w
        img = sim_liveview_144x96(bgr, augment=False)
        q = np.rint(img.astype(np.float64) * 127.0 / 127.5 - 127.0).astype(np.int8)
        sx, sy = (IN_W, IN_H) if split == "web_test" else (IN_W / w, IN_H / h)
        targets = [(m, x * sx, y * sy, (x + bw) * sx, (y + bh) * sy) for m, x, y, bw, bh in boxes]
        return split, q, targets

    with ThreadPoolExecutor(max_workers=8) as ex:
        frames = list(ex.map(prep, records))

    head_q16 = np.asarray(meta["head_q16"], dtype=np.int64)
    NCELL = GRID_W * GRID_H
    p_idx = np.arange(NCELL)
    min_area = (IN_W * IN_H << 32) // 100
    max_area = min_area * 33

    rows = {"calibration": [], "camera_test": [], "web_test": []}
    for split, q, targets in frames:
        head = q31_forward_v32(meta, blob, q)
        logits = head.reshape(NCELL, HEAD_CH).astype(np.int64) * head_q16
        gate = int(logits[:, 8].sum() / NCELL)
        w = lut(logits[:, 2], 163840, exp_tab) * 256
        h = lut(logits[:, 3], 163840, exp_tab) * 256
        ox = lut(logits[:, 0], 524288, sig_tab)
        oy = lut(logits[:, 1], 524288, sig_tab)
        cx = ((p_idx % GRID_W) * Q16 + ox) * STRIDE
        cy = ((p_idx // GRID_W) * Q16 + oy) * STRIDE
        x0 = np.clip((cx - w // 2) >> 16, 0, IN_W)
        y0 = np.clip((cy - h // 2) >> 16, 0, IN_H)
        x1 = np.clip((cx + w // 2) >> 16, 0, IN_W)
        y1 = np.clip((cy + h // 2) >> 16, 0, IN_H)
        valid = ((w * h >= min_area) & (w * h <= max_area) &
                 (w <= 104 * Q16) & (h <= 72 * Q16) & (x1 > x0) & (y1 > y0))
        cls_lg = logits[:, 5:8]
        mode = cls_lg.argmax(axis=1)
        cls_s = np.sort(cls_lg, axis=1)[:, 2]
        match = np.zeros(NCELL, dtype=bool)
        tiers = np.zeros(3, dtype=bool)
        for tm, tx0, ty0, tx1, ty1 in targets:
            tiers[tm] = True
            ix = np.maximum(0.0, np.minimum(x1, tx1) - np.maximum(x0, tx0))
            iy = np.maximum(0.0, np.minimum(y1, ty1) - np.maximum(y0, ty0))
            inter = ix * iy
            union = (x1 - x0) * (y1 - y0) + (tx1 - tx0) * (ty1 - ty0) - inter
            match |= (mode == tm) & (inter >= 0.30 * union)
        rows[split].append((gate, logits[:, 4], cls_s, mode, valid, match, tiers))

    def score(items, gt, ot, ct):
        pos = neg = hits = fp = any_m = 0
        pt = {0: [0, 0], 1: [0, 0], 2: [0, 0]}
        for gate, obj, cls_s, mode, valid, match, tiers in items:
            is_pos = bool(tiers.any())
            if is_pos:
                pos += 1
                if (valid & match).any():
                    any_m += 1
                for m in range(3):
                    if tiers[m]:
                        pt[m][0] += 1
            else:
                neg += 1
            if gate < gt:
                continue
            locked_any = hit_any = False
            for m in range(3):
                ok = valid & (cls_s >= ct) & (mode == m)
                if not ok.any():
                    continue
                sc = np.where(ok, obj, -2**30)
                best = int(sc.argmax())
                if sc[best] > ot:
                    locked_any = True
                    if tiers[m] and match[best]:
                        hit_any = True
                        pt[m][1] += 1
            if is_pos and hit_any:
                hits += 1
            if (not is_pos) and locked_any:
                fp += 1
        return {
            "pos": pos, "neg": neg, "hits": hits, "fp": fp, "any_m": any_m,
            "rec": round(hits / max(1, pos) * 100, 1),
            "fp_r": round(fp / max(1, neg) * 100, 1),
            "air": f"{pt[0][1]}/{pt[0][0]}",
            "veh": f"{pt[1][1]}/{pt[1][0]}",
            "ves": f"{pt[2][1]}/{pt[2][0]}",
        }

    cal = rows["calibration"]
    best = (-1.0, 0, 0, 0)
    gates = np.percentile([x[0] for x in cal], np.linspace(25, 85, 13)).astype(int)
    for gt in gates:
        for ot in (-98304, -65536, -32768, 0, 32768):
            for ct in (-65536, -32768, 0, 32768, 65536):
                r = score(cal, int(gt), ot, ct)
                if r["fp_r"] <= 4.0 and r["rec"] > best[0]:
                    best = (r["rec"], int(gt), ot, ct)
    _, gt, ot, ct = best
    return {
        "macs": meta["total_macs"],
        "weight_bytes": meta["weight_bytes"],
        "thr": [gt, ot, ct],
        "cal": score(cal, gt, ot, ct),
        "camera_test": score(rows["camera_test"], gt, ot, ct),
        "web_test": score(rows["web_test"], gt, ot, ct),
        "mixed_test": score(rows["camera_test"] + rows["web_test"], gt, ot, ct),
    }

def load_birdeye(path=Path(__file__).with_name("v32_birdeye_best.pt")):
    """Restore the folded FP32 checkpoint including non-serialized BN epsilon."""
    net = EdgeNetV32()
    net.load_state_dict(torch.load(path, map_location="cpu", weights_only=True), strict=True)
    for _, kind, _, bn, *_ in net.iter_ops():
        if kind == 0:
            bn.eps = 1e-12
    return net.eval()
