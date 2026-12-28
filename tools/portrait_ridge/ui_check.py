"""Replay all photo menu variants and the prototype AF marker with C 1.70's stock menu tables."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB
from unicorn.arm_const import UC_CPU_ARM_CORTEX_A7, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_SP

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT))
from extensions.build_modules import EXTENSIONS, SDK_INCLUDE_DIRS
from tools.build import BASE, extract_master


def check(directory, firmware, trial):
    # No images or training needed. Feed a synthetic pair to the real apply path.
    (directory / 'feature_registry.h').write_text('#define Z72_FEATURE_COUNT 1u\n')
    (directory / 'ridge_weights.h').write_text(
        'enum { RIDGE_GATE=1 }; static const int8_t ridge_weights[RIDGE_CELLS][16]={{0}};\n')
    args = ['clang', '--target=arm-none-eabi', '-mcpu=cortex-a9', '-mthumb', '-mfloat-abi=soft',
            '-Os', '-ffreestanding', '-fno-builtin', '-fdata-sections', '-ffunction-sections',
            '-I', directory, '-I', EXTENSIONS / 'plugins', *[f'-I{p}' for p in SDK_INCLUDE_DIRS]]
    if trial:
        args.append('-DZ72_PEOPLE_RIDGE')
    if trial >= 2:
        args.extend(['-DZ72_PEOPLE_SEARCH', '-DZ72_BIRD_S4'])
        (directory / 'face_cascade.h').write_text('static const struct search_tree search_trees[SEARCH_TREES];\n')
    if trial == 3:
        args.append('-DZ72_PEOPLE_PAIR')
        (directory / 'pair_weights.h').write_text(
            'enum { PAIR_GAIN=1 }; static const int8_t pair_weights[405][3]={{0}};\n')
    objects = []
    units = ['MENU', 'EYES', 'BOXES'] if trial else ['MENU']
    if trial >= 2:
        units.append('LUMA')
    for unit in units:
        objects.append(directory / f'{unit}.o')
        subprocess.run([*args, '-DTEST_' + unit, '-c', HERE / 'ui_check.c', '-o', objects[-1]], check=True)
    runtime = directory / 'runtime.o'
    subprocess.run([*args, '-c', EXTENSIONS / 'sdk/core/runtime.c', '-o', runtime], check=True)
    target = directory / 'ui.elf'
    subprocess.run(['ld.lld', '--gc-sections', '-Ttext=0x10000', '-e', 'probe', *objects, runtime,
                    '-o', target], check=True)
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A7)
    cpu.mem_map(BASE, (len(firmware)+4095) & ~4095)
    cpu.mem_write(BASE, firmware)
    src, dst, size = struct.unpack_from('<III', firmware, 0xc018)
    cpu.mem_map(0xb1800000, 32 << 20)
    if trial >= 2:
        cpu.mem_map(0x48000000, 1 << 20)
    cpu.mem_write(dst, firmware[src-BASE:src-BASE+size])
    cpu.mem_map(0x10000, 0x100000)
    with target.open('rb') as handle:
        elf = ELFFile(handle)
        for seg in elf.iter_segments():
            if seg['p_type'] == 'PT_LOAD' and seg['p_filesz']:
                cpu.mem_write(seg['p_vaddr'], seg.data())
        cpu.reg_write(UC_ARM_REG_SP, 0x10f000)
        cpu.reg_write(UC_ARM_REG_LR, 0x100001)
        cpu.emu_start(elf['e_entry'], 0x100000, count=4000000)
    if cpu.reg_read(UC_ARM_REG_PC) != 0x100000:
        raise RuntimeError('Menu replay failed to return')
    if line := cpu.reg_read(UC_ARM_REG_R0):
        raise AssertionError(f'ui_check.c line {line}')
    print('PASS', ['standard On/Off menu', 'eye modes and marker', 'independent, fallback and photo luma log',
                   'pair verifier, independent and fallback modes, marker and photo luma log'][trial])


if __name__ == '__main__':
    firmware = extract_master(Path(sys.argv[1]).read_bytes())
    with tempfile.TemporaryDirectory() as tmp:
        for experimental in range(4):
            check(Path(tmp), firmware, experimental)
