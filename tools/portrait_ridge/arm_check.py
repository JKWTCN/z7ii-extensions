"""Verify both ARM builds against host C and count executed instructions for native faces."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import struct
import subprocess
import tempfile

from elftools.elf.elffile import ELFFile
import numpy as np
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE
from unicorn.arm_const import (UC_CPU_ARM_CORTEX_A7, UC_CPU_ARM_CORTEX_A9,
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP, UC_ARM_REG_LR,
                               UC_ARM_REG_PC)

from fit import HERE, candidate, compile_replay
from samples import samples

FULL = (0, 0, 384, 256)
UNKNOWN = (-1, -1)
STOP, ARGS, OUT, STACK = 0x200000, 0x201000, 0x201100, 0x20f000


def build(tmp, ext, cpu, name, model=None, *, search=False, pair_cost=False, verify_pairs=True):
    obj = tmp / f'{name}.o'
    target = obj.with_suffix('.elf')
    extra = ['-DZ72_PEOPLE_RIDGE', '-I', model] if model is not None else []
    if search:
        extra.extend(['-DZ72_PEOPLE_SEARCH', '-I', tmp])
        if verify_pairs and (model / 'pair_weights.h').is_file():
            extra.append('-DZ72_PEOPLE_PAIR')
        if pair_cost:
            extra.append('-DTEST_PAIR_COST')
    subprocess.run(['clang', '--target=arm-none-eabi', '-mcpu=' + cpu, '-mthumb', '-mfloat-abi=soft',
                    '-Os', '-fPIC', '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
                    '-ffunction-sections', '-fdata-sections', '-DZ72_BIRD_S4',
                    '-I', ext / 'sdk/core', '-I', ext / 'sdk/abi', '-I', ext / 'plugins/people_af',
                    *extra, '-c', HERE / 'arm_check.c', '-o', obj], check=True)
    subprocess.run(['ld.lld', '--gc-sections', '--no-undefined', '-Ttext=0x10000',
                    '-e', 'probe', obj, '-o', target], check=True)
    return target


class Worker:
    def __init__(self, target, profile, *, count=True):
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        uc.ctl_set_cpu_model(profile)
        uc.mem_map(0x10000, 0x200000)
        with target.open('rb') as handle:
            elf = ELFFile(handle)
            for seg in elf.iter_segments():
                if seg['p_type'] == 'PT_LOAD' and seg['p_vaddr'] + seg['p_memsz'] > STOP:
                    raise ValueError('Worker image overlaps the emulator control area')
                if seg['p_type'] == 'PT_LOAD' and seg['p_filesz']:
                    uc.mem_write(seg['p_vaddr'], seg.data())
            self.symbols = {s.name: s['st_value'] for s in elf.get_section_by_name('.symtab').iter_symbols()}
            self.size = elf.get_section_by_name('.symtab').get_symbol_by_name('answer')[0]['st_size']
        if count:
            uc.hook_add(UC_HOOK_CODE, self.count)

    def count(self, *_):
        self.instructions += 1

    def run(self, frame, box, roi=FULL, known=UNKNOWN, *, mode=1, search=None):
        uc = self.uc
        self.instructions = 0
        uc.mem_write(self.symbols['answer'], bytes(self.size))
        uc.mem_write(self.symbols['pixels'], frame.tobytes())
        extra = search if search is not None else (4 | mode,)
        uc.mem_write(ARGS, struct.pack('<' + 'i' * (10+len(extra)), *box, *roi, *known, *extra))
        uc.mem_write(STACK - 8192, b'\xa5' * 8192)
        for reg, val in [(UC_ARM_REG_R0, ARGS), (UC_ARM_REG_R1, OUT),
                         (UC_ARM_REG_SP, STACK), (UC_ARM_REG_LR, STOP | 1)]:
            uc.reg_write(reg, val)
        uc.emu_start(self.symbols['probe'], STOP, count=20000000 if search else 4000000)
        if uc.reg_read(UC_ARM_REG_PC) != STOP or uc.reg_read(UC_ARM_REG_SP) != STACK:
            raise RuntimeError('Worker failed to return within the instruction budget')
        usage = len(uc.mem_read(STACK - 8192, 8192).lstrip(b'\xa5'))
        length = 12 if search else 7
        result = struct.unpack(f'<{length}i', uc.mem_read(OUT, 4*length))
        return result, self.instructions, usage


def verify(args, tmp, lib, table, gate, cpu, cases):
    old = build(tmp, args.upstream, cpu, 'original')
    new = build(tmp, args.trial, cpu, 'trial', args.model)
    # The common SDK gain curve uses UDIV even in the A9-targeted build.
    baseline, trial = Worker(old, UC_CPU_ARM_CORTEX_A7), Worker(new, UC_CPU_ARM_CORTEX_A7)
    native_a9 = Worker(new, UC_CPU_ARM_CORTEX_A9) if cpu == 'cortex-a9' else None
    totals = defaultdict(list)
    checks = a9_checks = stack = 0
    hit = None
    for frame, box, _ in cases:
        for light, image in [('original', frame), ('quarter', frame // 4)]:
            eyes = np.zeros((2, 3), np.int32)
            mask = lib.baseline(image, box, eyes)
            score, xy = candidate(lib, image, box, table)
            fast = mask >= 0 and score >= gate
            mask = max(0, mask)
            expected = (mask, mask, int(bool(mask)), *eyes[:, :2].ravel())
            alt = (3, 0, 1, *xy.ravel()) if fast else expected
            before, n, _ = baseline.run(image, box)
            normal = trial.run(image, box)[0]
            after, m, used = trial.run(image, box, mode=2)
            only, k, used_only = (native_a9 or trial).run(image, box, mode=3)
            if before != expected or normal != before or after != alt:
                raise AssertionError((cpu, light, box, before, expected, normal, after, alt))
            if only != (alt if fast else (0,)*7):
                raise AssertionError(('Prototype only', cpu, light, box, only))
            stack = max(stack, used, used_only)
            totals[light].append((n, m, k, int(fast)))
            checks += 1
            if fast:
                hit = image, box
                if native_a9:
                    if native_a9.run(image, box, mode=2)[0] != alt:
                        raise AssertionError('A9 fast path mismatch')
                    a9_checks += 1
    if hit is None:
        raise ValueError('No accepted examples for control tests. Increase --count.')
    image, box = hit
    # Known stock eye, excluded left eye, edge, tiny box, failed raw patch.
    for case in [(image, box, FULL, (box[0], box[1])),
                 (image, box, (box[0], 0, 384, 256)),
                 (image, (2, 128, 64, 64)), (image, (192, 128, 16, 16)),
                 (np.full_like(image, 80), box)]:
        if baseline.run(*case)[0] != trial.run(*case, mode=2)[0]:
            raise AssertionError('Fallback changed the native result')
        checks += 1
    report = dict(checked=checks, regular_on_checks=2*len(cases), prototype_only_checks=2*len(cases),
                  a9_fast_checks=a9_checks, peak_stack_touched=stack)
    for light, rows in totals.items():
        before, after, only, accepted = np.array(rows).T
        report[light] = dict(n=len(rows), skipped=int(accepted.sum()),
                             baseline=int(before.mean()), hybrid=int(after.mean()), prototype_only=int(only.mean()),
                             savings_pct=round(float(100 * (1 - after.sum()/before.sum())), 2),
                             fast_mean=int(after[accepted == 1].mean()) if accepted.any() else None,
                             max_extra=int((after - before).max()))
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('data', 'model', 'upstream', 'trial'):
        p.add_argument(name, type=Path)
    p.add_argument('--count', type=int, default=24)
    args = p.parse_args()
    if args.count < 1:
        p.error('--count must be positive')
    # Reservoir sample without selecting for success or keeping every image.
    cases = []
    rng = np.random.default_rng(72)
    for i, case in enumerate(samples(args.data, 'test')):
        if i < args.count:
            cases.append(case)
        elif (index := rng.integers(i+1)) < args.count:
            cases[index] = case
    with tempfile.TemporaryDirectory() as folder, np.load(args.model / 'weights.npz') as weights:
        tmp = Path(folder)
        lib = compile_replay(tmp, args.upstream, True)
        result = {cpu: verify(args, tmp, lib, weights['table'], int(weights['gate']), cpu, cases)
                  for cpu in ('cortex-a9', 'cortex-a7')}
        print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
