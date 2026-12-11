# SPDX-License-Identifier: MIT
"""Compiled ARM Starlight/service tests using synthetic RAM and native boundaries.

No Nikon firmware is loaded or executed. Requires Unicorn and LLVM; optionally
set Z72_TEST_ZIG to a local Zig executable. Native mutex, queue, settings and
patch transactions are supplied; this is not a dual-core or ISP emulator.
"""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from extensions.tools import module
from extensions.build_modules import SDK, SDK_INCLUDE_DIRS

FIXTURE = r'''
#include "menu.c"
int test_selected=-1,test_save_ok=1;
z72_u32 test_saved,test_saves,test_cell,test_patch_calls,test_processor_calls;
z72_u32 test_patch_result=Z72_INLINE_READY,test_dispatch;
int extension_settings_select(struct extension_settings_file *file)
{ return file->valid(test_selected) ? test_selected : -1; }
int extension_settings_save(const struct extension_settings_file *file,z72_u32 value)
{ ++test_saves;test_saved=value;return test_save_ok && file->valid(value); }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *site,z72_u32 target)
{
    ++test_patch_calls;test_dispatch=target;
    if(site->site!=0x102e49feu || site->original!=0x41f0e92du ||
       site->continuation!=0x4604460du || site->island!=0x100fffc8u) return Z72_INLINE_MISMATCH;
    return test_patch_result;
}
void test_restore(void) { restore(); }
z72_u32 test_status(void) { return status(); }
z72_u32 test_save(z72_u32 value)
{ parent_status=&test_cell;parent_row=0;return save(value); }
static z72_u32 processor(z72_u32 handle,const z72_u32 *root,z72_u32 a,z72_u32 b)
{ ++test_processor_calls;return z72_color_publisher_forward(handle,root,a,b); }
void test_bind_processor(void) { z72_color_publisher_bind(processor); }
z72_u32 z72_main(const struct z72_api *api) { (void)api;return 0; }
'''


def fnv_bytes(size, expected, salt=0):
    """Synthesize a checksum fixture by a 2+2-byte meet in the middle."""
    prefix = bytes([salt])+bytes(size-5)
    start = 2166136261
    for byte in prefix:
        start = (start ^ byte)*16777619 & 0xffffffff
    forward = {}
    for a in range(256):
        middle = (start ^ a)*16777619 & 0xffffffff
        for b in range(256):
            forward[(middle ^ b)*16777619 & 0xffffffff] = (a, b)
    inverse = pow(16777619, -1, 1 << 32)
    for d in range(256):
        before_d = (expected*inverse & 0xffffffff) ^ d
        for c in range(256):
            before_c = (before_d*inverse & 0xffffffff) ^ c
            if before_c in forward:
                return prefix + bytes((*forward[before_c], c, d))
    if salt<255:
        return fnv_bytes(size, expected, salt+1)
    raise AssertionError('No synthetic FNV suffix found')


class StarlightTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory(prefix='z72-starlight-test-') as temp:
            directory = Path(temp)
            source = directory / 'fixture.c'
            source.write_text(FIXTURE, encoding='ascii')
            (directory / 'feature_registry.h').write_text('#define Z72_FEATURE_COUNT 1u\n')
            run = subprocess.run
            def llvm(args, *a, **kw):
                zig = os.environ.get('Z72_TEST_ZIG')
                if zig and str(args[0]) in ('clang', 'ld.lld.exe', 'ld.lld'):
                    compiler = args[0] == 'clang'
                    args = [zig, 'clang' if compiler else 'ld.lld', *args[1:]]
                    if compiler:
                        args += ['-isystem', str(Path(zig).parent / 'lib/include')]
                return run(args, *a, **kw)
            with patch.object(subprocess, 'run', llvm):
                cls.packed, cls.report = module.build(source, SDK/'display/color_publisher.c',
                    ROOT/'extensions/plugins/starlight_view/boost.c', SDK/'core/runtime.c', sdk_dir=SDK,
                    include_dirs=(*SDK_INCLUDE_DIRS, directory, ROOT/'extensions/plugins/starlight_view'))
        cls.hash_fixtures = [(address, fnv_bytes(size, expected)) for address, size, expected in
                             [(0x102e49fe, 1372, 0x4e0c5884), (0x103d58d0, 140, 0x555f2edd),
                              (0x103d1e5c, 58, 0x3099b367)]]

    def setUp(self):
        self.u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        for address, size in [(0x10000000, 0x500000), (0x10600000, 0x100000),
                              (0xb1000000, 0x10000), (0xb1800000, 0x100000),
                              (0xb2000000, 0x600000), (0xb2bb0000, 0x20000),
                              (0xb3000000, 0x200000), (0x40000000, 0x1000)]:
            self.u.mem_map(address, size)
        image = bytearray(self.packed[64:64+self.report['image_bytes']])
        for offset in self.report['relocations']:
            struct.pack_into('<I', image, offset, struct.unpack_from('<I', image, offset)[0]+0xb3000000)
        self.u.mem_write(0xb3000000, bytes(image))
        for address, data in self.hash_fixtures:
            self.u.mem_write(address, data)
        self.root, self.matrix, self.table = 0xb1001000, 0xb1002000, 0xb1003000
        self.live, self.photo = 0xb1004000, 0xb1004100
        self.put(0xb18095c8, self.live, self.photo)
        self.put(self.photo+4, 1)
        self.put(self.root+21*4, self.matrix)
        self.put(self.root+25*4, self.table)
        self.put(0xb202f728, 0xb1821b1c)
        self.put(0xb181d3a4, 1)
        self.put(0xb238d45c, 1)
        self.events, self.uploads, self.rgb_uploads = [], [], []
        self.depth, self.queue, self.native_result = 0, 99, 0
        self.mutex_valid, self.mutex_created = True, 0
        self.set_bank(1)

        def hook(u, address, size, _):
            r0, r1, r2, r3 = (u.reg_read(reg) for reg in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3))
            result = 0
            if address == 0x103d58d0:
                self.mutex_created += 1
                self.put(r0, 123 if self.mutex_valid else 0, 0xffffffff)
            elif address == 0x103d5918:
                self.depth += 1
                self.assertEqual(self.depth, 1)
            elif address == 0x103d58fa:
                self.assertEqual(self.depth, 1)
                self.depth -= 1
            elif address == 0x102e4a02:
                self.assertEqual(self.depth, 1)
                self.uploads.append((r0, r1, r2, r3, self.snapshot(r1)))
                sp = u.reg_read(UC_ARM_REG_SP)
                saved = self.word(sp+20)
                u.reg_write(UC_ARM_REG_SP, sp+24)
                u.reg_write(UC_ARM_REG_R0, self.native_result)
                u.reg_write(UC_ARM_REG_PC, saved)
                return
            elif address == 0x102e56c8:
                self.assertEqual(self.depth, 1)
                self.rgb_uploads.append(self.nodes(r1))
            elif address == 0x101010de:
                result = self.queue
            elif address == 0x10101000:
                self.events.append((r0, r1, r2))
            elif address == 0x1061d412:
                result = 42
            elif address == 0x10100ee0:
                pass
            elif address == 0x10360fac:
                u.mem_write(r0, bytes(u.mem_read(r1, r2)))
                result = r0
            else:
                self.fail(f'Unexpected native boundary {address:#x}')
            u.reg_write(UC_ARM_REG_R0, result)
            u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))
        self.u.hook_add(UC_HOOK_CODE, hook, begin=0x10000000, end=0x10700000)

    def put(self, address, *values):
        self.u.mem_write(address, struct.pack('<'+'I'*len(values), *[v & 0xffffffff for v in values]))
    def word(self, address):
        return struct.unpack('<I', self.u.mem_read(address, 4))[0]
    def symbol(self, name):
        return 0xb3000000+self.report['symbols'][name]
    def set_global(self, name, value):
        self.put(self.symbol(name), value)
    def call(self, name, *args):
        for reg, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            self.u.reg_write(reg, value)
        self.u.reg_write(UC_ARM_REG_SP, 0xb31ff000)
        self.u.reg_write(UC_ARM_REG_LR, 0x40000001)
        entry = self.symbol(name) if isinstance(name, str) else name
        self.u.emu_start(entry | 1, 0x40000000, count=2000000)
        self.assertEqual(self.u.reg_read(UC_ARM_REG_PC), 0x40000000)
        return self.u.reg_read(UC_ARM_REG_R0)
    def start(self, enabled=1):
        self.assertEqual(self.call('z72_color_publisher_prepare'), 1)
        self.set_global('test_selected', enabled)
        self.call('test_restore')
        self.call('starlight_install')
        self.call('starlight_update')
    def set_bank(self, bank):
        self.u.mem_write(self.matrix+0x3a, bytes([bank]))
        self.put(self.table, *[0]*6)
        values = [min(i*64, 4095) for i in range(65)]+[0xa55a]
        for channel in range(3):
            address = 0xb1005000+channel*0x100
            self.u.mem_write(address, struct.pack('<66H', *values))
            self.put(self.table+4*(channel*2+bank), address)
    def nodes(self, table):
        return [list(struct.unpack('<66H', self.u.mem_read(self.word(table+4*i), 132)))
                if self.word(table+4*i) else None for i in range(6)]
    def snapshot(self, root):
        try:
            return self.nodes(self.word(root+25*4))
        except UcError:
            return None  # Supplied native boundary need not dereference rejected input.
    def forward(self, handle=None):
        return self.call('z72_color_publisher_forward', self.live if handle is None else handle, self.root, 17, 23)

    def test_missing_invalid_saved_setting_defaults_off_and_failed_save_preserves_state(self):
        for value in (-1, 0, 2):
            self.set_global('test_selected', value)
            self.call('test_restore')
            self.assertEqual(self.call('starlight_enabled'), 0)
            self.assertEqual(self.call('test_status'), 0xd1)
        self.set_global('test_save_ok', 0)
        self.assertEqual(self.call('test_save', 1), 1)
        self.assertEqual(self.call('starlight_enabled'), 0)
        self.set_global('test_save_ok', 1)
        self.assertEqual(self.call('test_save', 1), 0)
        self.assertEqual(self.call('test_status'), 0xd2)

    def test_on_boosts_both_native_65_node_banks_without_touching_inputs_or_padding(self):
        self.start()
        for bank in (0, 1):
            self.set_bank(bank)
            before = bytes(self.u.mem_read(0xb1001000, 0x4400))
            self.forward()
            self.assertNotEqual(self.uploads[-1][1], self.root)
            for channel in range(3):
                nodes = self.uploads[-1][4][2*channel+bank]
                self.assertEqual(nodes[:3], [0, 245, 468])
                self.assertEqual(nodes[64:], [4095, 0xa55a])
                self.assertEqual(nodes[:65], sorted(nodes[:65]))
            self.assertEqual(bytes(self.u.mem_read(0xb1001000, 0x4400)), before)
            self.assertEqual(self.uploads[-1][2:4], (17, 23))

    def test_repeated_uploads_do_not_accumulate_boost_and_native_error_is_preserved(self):
        self.start()
        self.forward()
        first = self.uploads[-1][4]
        self.native_result = 9
        self.assertEqual(self.forward(), 9)
        self.assertEqual(self.uploads[-1][4], first)
        self.assertEqual(self.depth, 0)

    def test_fractional_node_and_off_republish_restore_native_values(self):
        self.start()
        self.u.mem_write(0xb1005000+2, struct.pack('<H', 32))
        self.forward()
        self.assertEqual(self.uploads[-1][4][1][1], 123)
        self.call('test_save', 0)
        self.call('starlight_update')
        self.forward()
        self.assertEqual(self.uploads[-1][1], self.root)
        self.assertEqual(self.uploads[-1][4][1][1], 32)

    def test_off_movie_capture_and_foreign_handles_pass_through(self):
        self.start(0)
        self.forward()
        self.assertEqual(self.uploads[-1][1], self.root)
        self.call('test_save', 1)
        for handle in (self.photo, self.live+16):
            self.forward(handle)
            self.assertEqual(self.uploads[-1][1], self.root)
        for address, value in ((0xb25519b8, 1), (0xb2018820, 5), (0xb2018820, 6), (0xb2018820, 7)):
            self.put(address, value)
            self.forward()
            self.assertEqual(self.uploads[-1][1], self.root)
            self.put(address, 0)

    def test_invalid_matrix_pointer_layout_or_node_passes_through(self):
        self.start()
        for address, value in ((self.root+84, 0x10), (self.root+100, 0xbffffff0),
                               (self.table, 0xb1006000), (self.table+4, 0xbffffff0)):
            old = self.word(address)
            self.put(address, value)
            self.forward()
            self.assertEqual(self.uploads[-1][1], self.root)
            self.put(address, old)
        self.u.mem_write(0xb1005000+16, struct.pack('<H', 4096))
        self.forward()
        self.assertEqual(self.uploads[-1][1], self.root)

    def test_direct_rgb_path_uses_same_filter_with_unaligned_cached_matrix(self):
        self.start()
        cached = 0xb1007002
        self.u.mem_write(cached, bytes(self.u.mem_read(self.matrix, 176)))
        self.call('z72_color_publisher_rgb', self.live, self.table, cached)
        self.assertEqual(self.rgb_uploads[-1][1][:3], [0, 245, 468])
        self.call('test_save', 0)
        self.call('z72_color_publisher_rgb', self.live, self.table, cached)
        self.assertEqual(self.rgb_uploads[-1][1][:3], [0, 64, 128])

    def test_shared_hook_is_idempotent_and_processor_calls_filtered_continuation(self):
        self.start()
        self.call('test_bind_processor')
        dispatch = self.word(self.symbol('test_dispatch'))
        self.call(dispatch, self.live, self.root, 17, 23)
        self.assertEqual(self.word(self.symbol('test_processor_calls')), 1)
        self.assertEqual(self.uploads[-1][4][1][:3], [0, 245, 468])
        self.assertEqual(self.call('z72_color_publisher_install'), 1)
        self.assertEqual(self.word(self.symbol('test_patch_calls')), 1)

    def test_hash_guard_refuses_changed_code_without_installing(self):
        old = self.u.mem_read(0x102e49fe, 1)[0]
        self.u.mem_write(0x102e49fe, bytes([old ^ 0xff]))
        self.assertEqual(self.call('z72_color_publisher_prepare'), 0)
        self.assertEqual(self.call('z72_color_publisher_install'), 2)
        self.assertEqual(self.word(self.symbol('test_patch_calls')), 0)

    def test_preflight_allocates_nothing_and_bad_mutex_refuses_installation(self):
        self.assertEqual(self.call('z72_color_publisher_prepare'), 1)
        self.assertEqual(self.mutex_created, 0)
        self.mutex_valid = False
        self.assertEqual(self.call('z72_color_publisher_install'), 2)
        self.assertEqual(self.word(self.symbol('test_patch_calls')), 0)

    def test_busy_install_retries_without_activating_filter(self):
        self.set_global('test_patch_result', 0)
        self.start()
        self.assertEqual(self.call('starlight_filter', self.live, self.root), self.root)
        self.set_global('test_patch_result', 1)
        self.call('starlight_update')
        self.assertNotEqual(self.call('starlight_filter', self.live, self.root), self.root)

    def test_mismatched_install_keeps_boost_disabled_without_retrying(self):
        self.set_global('test_patch_result', 2)
        self.start()
        self.assertEqual(self.call('starlight_filter', self.live, self.root), self.root)
        self.call('starlight_update')
        self.assertEqual(self.word(self.symbol('test_patch_calls')), 1)

    def test_refresh_retries_missing_queue_and_leaves_photo_properties_unchanged(self):
        self.queue = 0
        self.start()
        self.assertEqual(self.events, [])
        self.queue = 99
        self.call('starlight_update')
        self.assertEqual(self.events, [(99, 0x1677, 0), (99, 0x1684, 42)])
        self.call('starlight_update')
        self.assertEqual(len(self.events), 2)
        self.assertEqual(self.word(0xb2551958), 0)


if __name__ == '__main__':
    unittest.main()
