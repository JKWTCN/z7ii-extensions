"""Check local and companion face fallback and watch neural eye weights in Unicorn."""
import argparse
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from elftools.elf.elffile import ELFFile
from unicorn import UC_HOOK_MEM_READ
from unicorn.arm_const import (UC_CPU_ARM_CORTEX_A7, UC_ARM_REG_LR, UC_ARM_REG_PC,
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP)

from arm_check import ARGS, OUT, STACK, STOP, Worker
from fit import HERE, ROOT
from search_replay import Replay, portraits

sys.path.insert(0, str(ROOT))
from extensions.build_modules import EXTENSIONS, SDK_INCLUDE_DIRS


def build(tmp, model):
    (tmp / 'feature_registry.h').write_text('#define Z72_FEATURE_COUNT 1u\n')
    source = HERE / 'fallback_arm.c'
    objects = []
    for name, src, companion in [('worker', source, False), ('peer', source, True),
                                 ('sdk', EXTENSIONS / 'sdk/core/subject_af.c', False),
                                 ('copy', EXTENSIONS / 'sdk/core/runtime.c', True)]:
        objects.append(tmp / (name + '.o'))
        subprocess.run(['clang', '--target=arm-none-eabi', '-mthumb', '-mfloat-abi=soft',
                        '-mcpu=cortex-a7' if companion else '-mcpu=cortex-a9',
                        '-Os', '-ffreestanding', '-fno-builtin', '-ffunction-sections', '-fdata-sections',
                        '-DZ72_BIRD_S4', '-DZ72_PEOPLE_SEARCH', '-DZ72_PEOPLE_RIDGE', '-DZ72_PEOPLE_PAIR',
                        *(['-DZ72_SUBJECT_AF_SLAVE'] if companion else []), '-I', tmp, '-I', model,
                        '-I', EXTENSIONS / 'plugins/people_af', *[f'-I{p}' for p in SDK_INCLUDE_DIRS],
                        '-c', src, '-o', objects[-1]], check=True)
    target = tmp / 'test.elf'
    subprocess.run(['ld.lld', '--gc-sections', '-Ttext=0x10000', '-e', 'probe',
                    *objects, '-o', target], check=True)
    return target


def verify(args, tmp):
    replay = Replay(tmp, args.upstream, args.cascade, args.model, fallback=True)
    target = build(tmp, args.model)
    # The shared SDK uses UDIV. Use an A7 profile for this linked fixture.
    worker = Worker(target, UC_CPU_ARM_CORTEX_A7, count=False)
    uc = worker.uc
    uc.mem_map(0x1063c000, 4096)
    uc.mem_write(0x1063c7d4, bytes.fromhex('01207047'))  # property(FOCUS) returns 1
    reads = set()
    with target.open('rb') as stream:
        symbols = ELFFile(stream).get_section_by_name('.symtab')
        for name in ('people_ts_s2_fpn_1_eye_dw_w', 'people_ts_s2_head_eye_w'):
            weights = symbols.get_symbol_by_name(name)
            assert len(weights) == 2
            for s in weights:
                addr = s['st_value']
                uc.hook_add(UC_HOOK_MEM_READ, lambda *_, label=name: reads.add(label),
                            None, addr, addr + s['st_size'] - 1)

    def run(frame, epoch, tick, route, want, expected, requests, tracked):
        reads.clear()
        uc.mem_write(worker.symbols['answer'], bytes(worker.size))
        uc.mem_write(worker.symbols['pixels'], frame.tobytes())
        uc.mem_write(ARGS, struct.pack('<4I', route, tick, epoch, want))
        for reg, val in [(UC_ARM_REG_R0, ARGS), (UC_ARM_REG_R1, OUT),
                         (UC_ARM_REG_SP, STACK), (UC_ARM_REG_LR, STOP | 1)]:
            uc.reg_write(reg, val)
        uc.emu_start(worker.symbols['probe'], STOP, timeout=30000000)
        assert uc.reg_read(UC_ARM_REG_PC) == STOP and uc.reg_read(UC_ARM_REG_SP) == STACK
        result = struct.unpack('<11i', uc.mem_read(OUT, 44))
        mask, box, eyes, _ = expected
        assert result[:3] == (mask, requests, tracked), (result, expected)
        if mask >= 0:
            assert result[3:7] == tuple(box)
        if mask > 0:
            assert result[7:] == tuple(eyes.ravel())
        assert len(reads) == (2 if epoch & 7 == 1 else 0), (epoch, reads)

    face = rescue = None
    for frame, _, _ in portraits(args.data):
        candidate = replay.predict(frame, 3)
        if candidate[0] == 0 and candidate[3][0] == 0:
            face = frame, candidate
        if candidate[0] == 3 and candidate[3][0] == 3 and replay.predict(frame, 0)[0] == 3:
            rescue = frame, candidate
        if face is not None and rescue is not None:
            break
    assert face is not None and rescue is not None
    run(face[0], 13, 0, 0, 1, face[1], 0, 0)  # Eye miss must not ask for a neural face.
    frame, result = rescue
    miss = (-1, None, None, None)
    for route in (0, 1):
        run(frame, 17 + route*8, 65, route, 1, replay.predict(frame, 0), 1, 0)  # Positive controls.
        run(frame, 21 + route*8, 130, route, 1, result, 1, 0)
        for i in range(1, 4):
            run(frame, 21 + route*8, 130+65*i, route, 1, result, 0, 1)
    run(frame, 37, 500, 0, 0, (0, result[1], None, None), 1, 0)
    run(frame, 45, 565, 2, 1, miss, 1, 0)
    run(frame, 53, 630, 3, 1, miss, 1, 0)
    print('PASS both eye heads read in neural controls and skipped on local and peer fallback')
    print('PASS face-only, three tracked reuses, no eye stage, mismatched and late replies')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('upstream', 'model', 'cascade', 'data'):
        parser.add_argument(key, type=Path)
    with tempfile.TemporaryDirectory() as folder:
        verify(parser.parse_args(), Path(folder))
