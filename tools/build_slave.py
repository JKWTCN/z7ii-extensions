# SPDX-License-Identifier: MIT
"""Build the Z72S development slave member for dual-engine QEMU."""
import argparse
import binascii
import os
from pathlib import Path
import struct
import subprocess
import tempfile

if __package__:
    from .build import BASE, ROOT, sha
else:
    from build import BASE, ROOT, sha

STOCK_SHA = 'e0d2589cf036bbf8ce6e4c32f5f2bab61fe35e863660bf6a0ee8082d8a64e1bb'
APPEND = 0x1088cd40
HOOK = 0x100b5d22
AVAILABLE = 0x5a373241


def thumb_branch(site, target):
    displacement = target - (site + 4)
    if displacement & 1 or not -(1 << 24) <= displacement < (1 << 24):
        raise ValueError('Thumb branch target out of range')
    sign = (displacement >> 24) & 1
    j1 = 1 ^ sign ^ ((displacement >> 23) & 1)
    j2 = 1 ^ sign ^ ((displacement >> 22) & 1)
    return struct.pack('<HH', 0xf000 | sign << 10 | (displacement >> 12) & 0x3ff,
                       0x9000 | j1 << 13 | j2 << 11 | (displacement >> 1) & 0x7ff)


def build_slave(stock):
    if sha(stock) != STOCK_SHA or BASE + len(stock) - 2 != APPEND or binascii.crc_hqx(stock, 0):
        raise ValueError('Requires the exact original Z7II C 1.70 slave')
    with tempfile.TemporaryDirectory(prefix='z72-slave-host-') as temp:
        work = Path(temp)
        flags = ['clang', '--target=arm-none-eabi', '-mcpu=cortex-a7', '-mthumb',
                 '-mfloat-abi=soft', '-Os', '-ffreestanding', '-fno-builtin',
                 '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
                 '-fno-stack-protector', '-Wall', '-Wextra', '-Werror',
                 '-I', ROOT/'extensions/sdk/abi']
        objects = []
        for source in ('slave_entry.S', 'slave_startup.c', 'slave_loader.c'):
            obj = work/(Path(source).stem+'.o')
            subprocess.run([*flags, '-c', ROOT/'host'/source, '-o', obj], check=True)
            objects.append(obj)
        layout = work/'layout.ld'
        layout.write_text(f'''ENTRY(z72_slave_request_hook)
SECTIONS {{
    . = {APPEND:#x};
    .extension : {{ *(.text.entry) *(.text .text.*) *(.rodata .rodata.*) }}
    .data : {{ *(.data .data.*) *(.bss .bss.* COMMON) }}
    /DISCARD/ : {{ *(.ARM.exidx*) *(.ARM.extab*) *(.comment*) }}
    ASSERT(ADDR(.extension) == {APPEND:#x}, "Unexpected slave hook address")
    ASSERT(SIZEOF(.data) == 0, "Unexpected writable host section")
}}
''', encoding='ascii')
        elf, binary = work/'slave.elf', work/'slave.bin'
        subprocess.run(['ld.lld.exe' if os.name == 'nt' else 'ld.lld', '-T', layout,
                        '--no-undefined', *objects, '-o', elf], check=True)
        subprocess.run(['llvm-objcopy', '-O', 'binary', '--only-section=.extension', elf, binary], check=True)
        code = binary.read_bytes()
        if not 0 < len(code) <= 8192:
            raise ValueError('Unexpected slave loader size')
    patched = bytearray(stock[:-2])
    offset = HOOK - BASE
    if patched[offset:offset + 4] != bytes.fromhex('2d e9 ff 41'):
        raise ValueError('Unexpected card service entry instruction')
    patched[offset:offset + 4] = thumb_branch(HOOK, APPEND)
    source, destination, size = struct.unpack_from('<III', stock, 0xc064)
    padding = source - BASE + size
    if destination + size != 0xc1017d60 or stock[padding:padding + 12] != bytes(12):
        raise ValueError('Unexpected slave startup copy boundary')
    if struct.unpack_from('<III', stock, 0x14000) != (source, destination, size):
        raise ValueError('Unexpected slave scatter copy boundary')
    struct.pack_into('<I', patched, 0xc06c, size + 12)
    struct.pack_into('<I', patched, 0x14008, size + 12)
    struct.pack_into('<I', patched, padding, AVAILABLE)
    patched.extend(code)
    patched.extend(binascii.crc_hqx(patched, 0).to_bytes(2, 'big'))
    return bytes(patched)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--slave', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    slave = build_slave(args.slave.read_bytes())
    with args.output.open('xb') as output:
        output.write(slave)


if __name__ == '__main__':
    main()
