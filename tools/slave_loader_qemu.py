# SPDX-License-Identifier: MIT
"""Run the Z72S loader and native Thumb entries on the QEMU slave laboratory."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from module import ROOT, build, seal


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', required=True, help='QEMU executable, as seen by its host')
    parser.add_argument('--wsl', metavar='DISTRO', help='Run QEMU in this WSL distribution')
    args = parser.parse_args()
    compile_flags = ['clang', '--target=arm-none-eabi', '-mcpu=cortex-a7', '-marm', '-mfloat-abi=soft',
                     '-Os', '-ffreestanding', '-fno-builtin', '-fno-unwind-tables',
                     '-Wall', '-Wextra', '-Werror', '-I', ROOT/'extensions/sdk/abi', '-I', ROOT/'host']
    with tempfile.TemporaryDirectory(prefix='z72-slave-check-') as temp:
        work = Path(temp)
        examples = {
            'ok': (0, 0x29),
            'entry_error': (9, 0x63),
        }
        images = {}
        for name, (result, marker) in examples.items():
            source = work/f'{name}.c'
            source.write_text(f'''#include "slave.h"
static unsigned int count;
static unsigned int *volatile destination = &count;
unsigned int z72_main(const struct z72_slave_api *api)
{{
    if (api->abi!=1 || api->size!=12 || api->target!=0x01700072 || *destination)
        return 1;
    *destination = {marker};
    return {result};
}}
''', encoding='ascii')
            images[name], report = build(source, slave=True)
            assert report['bss_bytes'] == 4 and len(report['relocations']) == 1, report

        valid = images['ok']
        images['master'] = seal(b'Z72M' + valid[4:])
        images['bad_crc'] = valid[:-1] + bytes([valid[-1] ^ 1])
        images['bad_bss'] = seal(valid[:20] + struct.pack('<I', 0xffffffff) + valid[24:])
        images['bad_offset'] = seal(valid[:-4] + struct.pack('<I', 0xfffffffc))
        duplicate = bytearray(valid + valid[-4:])
        struct.pack_into('<I', duplicate, 12, len(duplicate))
        struct.pack_into('<I', duplicate, 28, 2)
        images['duplicate'] = seal(duplicate)
        (work/'modules.h').write_text('\n'.join(
            f'static const unsigned char {name}[] = {{{", ".join(map(str, data))}}};'
            for name, data in images.items()), encoding='ascii')
        subprocess.run([*compile_flags, '-c', ROOT/'host/slave_loader.c', '-o', work/'loader.o'],
                       check=True)
        subprocess.run([*compile_flags, '-I', work, '-c', ROOT/'tools/slave_loader_qemu.c',
                        '-o', work/'test.o'], check=True)
        (work/'test.ld').write_text('''ENTRY(_start)
SECTIONS {
    . = 0x40100000;
    .text : { *(.text.boot) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .bss (NOLOAD) : { *(.bss .bss.*) }
}
''', encoding='ascii')
        elf = work/'test.elf'
        subprocess.run(['ld.lld.exe' if os.name == 'nt' else 'ld.lld', '-T', work/'test.ld', '--no-undefined', work/'test.o',
                        work/'loader.o', '-o', elf], check=True)
        binary = work/'test.bin'
        subprocess.run(['llvm-objcopy', '-O', 'binary', elf, binary], check=True)
        prefix = ['wsl', '-d', args.wsl, '--exec'] if args.wsl else []
        binary_path = subprocess.check_output([*prefix, 'wslpath', '-a', str(binary)],
                                           text=True).strip() if prefix else str(binary)
        result = subprocess.run([*prefix, *(['timeout', '30s'] if prefix else []), args.qemu, '-M', 'nikon-z72-slave-lab',
                                 '-display', 'none', '-serial', 'none', '-monitor', 'none',
                                 '-nic', 'none', '-semihosting', '-device',
                                 f'loader,file={binary_path},addr=0x40100000,cpu-num=0,force-raw=on'],
                                timeout=45, capture_output=True, text=True)
        print(result.stdout + result.stderr, end='')
        result.check_returncode()
        if 'PASS Z72S' not in result.stdout + result.stderr:
            raise RuntimeError('QEMU exited before the Z72S acceptance marker')


if __name__ == '__main__':
    main()
