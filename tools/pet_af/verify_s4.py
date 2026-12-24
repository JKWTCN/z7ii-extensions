"""Verify exported S4 17-layer joint pet weights (overflow, C replay parity, optional Cortex-A7 ARM)."""

import argparse
from contextlib import ExitStack
from ctypes import CDLL, c_uint
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'bird_cascade'))
sys.path.insert(0, str(ROOT / 'extensions' / 'tools'))

from data import HEIGHT, WIDTH, features

BIRD_PLUGIN = ROOT / 'extensions' / 'plugins' / 'bird_af'
REPLAY_SRC = Path(__file__).resolve().parent / 'replay_s4.c'


def check_overflow(header: Path):
    text = header.read_text(encoding='ascii')
    arrays = {}
    for match in re.finditer(r'static\s+const\s+int(16|32)_t\s+(\w+)\[\]\s*=\s*\{([^}]*)\}', text, re.S):
        bits, name, body = int(match.group(1)), match.group(2), match.group(3)
        arrays[name] = np.asarray([int(x) for x in re.findall(r'-?\d+', body)],
                                  dtype=np.int16 if bits == 16 else np.int32)
    table = re.search(r'bird_joint_layers\[\]\s*=\s*\{(.*?)\};', text, re.S)
    assert table, f'Missing bird_joint_layers[] in {header}'
    layers = list(re.finditer(r'\{(\w+),(\w+),(\d+),(\d+),(\d+),(\d+),(\d+),(\d+)\}', table.group(1)))
    max_w, max_acc_pct, worst_layer, violations = 0, 0.0, -1, 0
    for idx, lm in enumerate(layers):
        wn, bn = lm.group(1), lm.group(2)
        inc, outc, _, _, dw, shift = map(int, lm.groups()[2:])
        w = arrays[wn].astype(np.int64)
        b = arrays[bn].astype(np.int64)
        limit = (1 << 31) - (1 << (shift - 1))
        mw = int(np.abs(w).max())
        max_w = max(max_w, mw)
        if dw:
            wt = w.reshape(9, inc).T
        else:
            in_pad = (inc + 3) & ~3
            out_pad = (outc + 3) & ~3
            wt = w.reshape(out_pad // 4, in_pad // 2, 4, 2).transpose(0, 2, 1, 3).reshape(out_pad, in_pad)[:outc, :inc]
        bound = np.abs(wt).sum(axis=1) * 8192 + np.abs(b)
        pct = float(100.0 * bound.max() / limit)
        if pct > max_acc_pct:
            max_acc_pct, worst_layer = pct, idx
        if mw > 32767 or bound.max() >= limit:
            violations += 1
    hm = re.search(r'PET_HEAD_GATE_Q9\s*=\s*(-?\d+)', text)
    bm = re.search(r'PET_BODY_GATE_Q9\s*=\s*(-?\d+)', text)
    return {
        'layers': len(layers),
        'head_gate_q9': int(hm.group(1)) if hm else 0,
        'body_gate_q9': int(bm.group(1)) if bm else 0,
        'max_abs_w': max_w,
        'max_acc_pct': round(max_acc_pct, 2),
        'worst_layer': worst_layer,
        'violations': violations,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('weights_dir', type=Path, help='Directory containing pet_fine_weights.h')
    parser.add_argument('--samples', type=int, default=6)
    parser.add_argument('--arm', action='store_true', help='Also run Cortex-A7 ARM module in Unicorn')
    args = parser.parse_args()

    header = (args.weights_dir.resolve() / 'pet_fine_weights.h')
    overflow = check_overflow(header)
    assert overflow['violations'] == 0, overflow
    report = {'header': header.name, 'overflow': overflow, 'samples': args.samples}

    rng = np.random.default_rng(72944)
    frames = [rng.integers(0, 256, size=(HEIGHT, WIDTH), dtype=np.uint8) for _ in range(args.samples)]

    with tempfile.TemporaryDirectory() as tmp, ExitStack() as cleanup:
        stage = Path(tmp) / 'stage'
        shutil.copytree(BIRD_PLUGIN, stage)
        shutil.copy2(header, stage / 'pet_fine_weights.h')
        lib_name = 'pet_s4_replay.dll' if sys.platform == 'win32' else 'pet_s4_replay.so'
        lib_path = Path(tmp) / lib_name
        flags = ['-std=c11', '-O3', '-shared']
        if sys.platform != 'win32':
            flags.append('-fPIC')
        subprocess.run(['clang', *flags, f'-I{stage}', str(REPLAY_SRC), '-o', str(lib_path)], check=True)
        lib = CDLL(str(lib_path))
        if sys.platform == 'win32':
            import _ctypes
            cleanup.callback(_ctypes.FreeLibrary, lib._handle)
        lib.pet_s4_replay_frame.argtypes = [
            np.ctypeslib.ndpointer(np.uint8, flags='C_CONTIGUOUS'),
            np.ctypeslib.ndpointer(np.int32, flags='C_CONTIGUOUS'),
        ]
        lib.pet_s4_replay_features.argtypes = [
            np.ctypeslib.ndpointer(np.int16, flags='C_CONTIGUOUS'), c_uint,
            np.ctypeslib.ndpointer(np.int32, flags='C_CONTIGUOUS'),
        ]

        expected = []
        for frame in frames:
            out_f = np.empty(10, dtype=np.int32)
            out_x = np.empty(10, dtype=np.int32)
            lib.pet_s4_replay_frame(np.ascontiguousarray(frame), out_f)
            feat = np.ascontiguousarray(features(frame, 4).transpose(1, 2, 0))
            lib.pet_s4_replay_features(feat, 1, out_x)
            np.testing.assert_array_equal(out_f, out_x)
            expected.append(out_f)
        report['host_frame_vs_features_exact'] = len(frames)

        if args.arm:
            from module import build
            from unicorn import UC_ARCH_ARM, UC_MODE_THUMB, Uc
            from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP

            packed, info = build(REPLAY_SRC, slave=True, include_dirs=(stage,))
            base, io, output, stop = 0x100000, 0x600000, 0x620000, 0x680000
            image = bytearray(packed[64:64 + info['image_bytes']])
            for off in info['relocations']:
                val, = struct.unpack_from('<I', image, off)
                struct.pack_into('<I', image, off, base + val)
            cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
            cpu.mem_map(base, (info['image_bytes'] + info['bss_bytes'] + 4095) & ~4095)
            cpu.mem_write(base, bytes(image))
            cpu.mem_map(io, 0x90000)
            for idx, (frame, exp) in enumerate(zip(frames, expected, strict=True)):
                cpu.mem_write(io, frame.tobytes())
                for reg, val in ((UC_ARM_REG_R0, io), (UC_ARM_REG_R1, output),
                                 (UC_ARM_REG_SP, stop - 16), (UC_ARM_REG_LR, stop + 1)):
                    cpu.reg_write(reg, val)
                cpu.emu_start(base + info['entry_offset'] + 1, stop, count=250_000_000)
                assert cpu.reg_read(UC_ARM_REG_PC) == stop, f'ARM replay did not return on frame {idx}'
                got = np.frombuffer(cpu.mem_read(output, exp.nbytes), dtype=np.int32)
                np.testing.assert_array_equal(got, exp)
            report['arm_a7_vs_host_exact'] = len(frames)

    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
