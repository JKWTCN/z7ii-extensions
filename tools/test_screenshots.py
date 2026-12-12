# SPDX-License-Identifier: MIT
"""Compiled ARM screenshot tests with synthetic display memory and an in-memory FS.

Requires Unicorn and Pillow; clang/ld.lld, or Z72_TEST_ZIG for local Zig.
No camera, card, firmware image or external emulator is used.
"""
from io import BytesIO
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from PIL import Image
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE, UC_HOOK_MEM_READ
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from extensions.tools import module
from extensions.build_modules import SDK, SDK_INCLUDE_DIRS

FIXTURE = r'''
#include "screenshots.c"
#include "inline_call.h"
char test_drive='B';
u32 test_directory=1;
u32 test_capture_owned;
int z72_photo_capture_owned(const struct z72_feature *except)
{ (void)except;return test_capture_owned; }
char extension_settings_module_drive(void) { return test_drive; }
int extension_settings_directory_ready(char value) { return value==test_drive && test_directory; }
int z72_f2_held(u32 packet,u32 button)
{ return (*(const u32 *)(packet+4)) & (button==0 ? 0x4000u : 0x200000u); }
int z72_f2_was_held(u32 packet,u32 button)
{ (void)packet;(void)button;return 0; }
int z72_f2_pressed(u32 packet,u32 button)
{ (void)packet;(void)button;return 0; }
void z72_f2_clear_key(u32 *packet,u32 button) { (void)packet;(void)button; }
u32 z72_f2_active_target(const struct z72_f2_action *action,u32 button)
{ (void)action;(void)button;return 0; }
int z72_f2_photo_context(void) { return 1; }
const struct z72_f2_action z72_fn_action={0};
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *site,u32 target)
{ (void)site;(void)target;return Z72_INLINE_BUSY; }
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *site,u32 target)
{ (void)site;(void)target;return Z72_INLINE_READY; }
void z72_features_observe_raw_input(u32 packet) { input(packet); }
void z72_diagnostics_u32(struct z72_diagnostic_log *log,const char *key,u32 value)
{ (void)log;(void)key;(void)value; }
void z72_photo_publish_image(u32 event,u32 argument) { CALL(0x106d2f6du,void,u32,u32)(event,argument); }
u32 test_defer_image(u32 event,u32 argument) { return shot_defer_image(event,argument); }
void test_view(u32 route,u32 frame) { view_observe(route,frame); }
u32 test_view_valid(void) { return view_valid; }
u32 test_view_reason(void) { return view_latest.reason; }
void test_load(void) { load(); }
u32 test_prepare(void) { return prepare(); }
void test_install(void) { install(); }
void test_input(u32 packet) { input(packet); }
void test_late_input(u32 packet) { late_input(packet); }
void test_flush(void) { attempt_log_flush(); }
void test_step(void) { step(); }
u32 test_view_waiting(void) { return view_waiting(); }
u32 test_status(void) { return status; }
u32 test_saved(void) { return shots; }
u32 test_pending_output(void) { return snapshot_output; }
u32 test_playback_small(void) {
    snapshot_width=32;snapshot_height=16;
    for (u32 i=0;i<32*16;++i) {
        unsigned char *p=snapshot_file+HEADER+4*i;
        p[0]=i/32<8 ? 240 : 0;p[1]=20;p[2]=i/32<8 ? 0 : 240;p[3]=255;
    }
    return save_playback();
}
void test_notice_update(void) { notice_update(); }
u32 test_notice_pending(void) { return notice_pending; }
u32 test_jpeg_status(void) { return jpeg_status; }
u32 test_jdetail(void) { return jpeg_detail; }
u32 test_jwork(void) { return jpeg_workspace_mode; }
u32 test_jbytes(void) { return jpeg_workspace_bytes; }
u32 test_playback_max_workspace(void) { snapshot_width=1280;snapshot_height=960;return save_playback(); }
u32 test_jpeg_notice_replayed(void) { return jpeg_notice_replayed; }
void test_bind_notices(void) { notice_bind(4000,0); }
void test_last_number(void) { next_number=9999; }
u32 z72_main(const struct z72_api *api) { (void)api;return 0; }
'''


class ScreenshotTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory(prefix='z72-shot-test-') as temp:
            directory = Path(temp)
            source = directory/'fixture.c'
            source.write_text(FIXTURE, encoding='ascii')
            raw_source=directory/'raw_fixture.c'
            native=ROOT/'extensions/plugins/f2_controls/native_input.c'
            raw_source.write_text('#include "'+native.as_posix()+'"\nvoid test_raw_stage(void) { input_stage(); }\n',encoding='ascii')
            wave_source=directory/'wave_fixture.c'
            wave=ROOT/'extensions/plugins/histogram_horizon/waveform.c'
            wave_source.write_text('#include "'+wave.as_posix()+'"\n'
                'void test_view(u32,u32);\n'
                'void z72_features_observe_display_frame(u32 r,u32 f) { test_view(r,f); }\n'
                'enum waveform_view histogram_waveform_view(void) { return WAVEFORM_HIDDEN; }\n'
                'u32 histogram_lcd_orientation(void) { return 0; }\n'
                'int waveform_painter_install(void) { return 1; }\n'
                'u32 test_owned_frame(u32 r,u32 p,u32 f) { return frame_ready(r,(void *)p,f); }\n',encoding='ascii')
            (directory/'feature_registry.h').write_text('#define Z72_FEATURE_COUNT 1u\n')
            run = subprocess.run
            def llvm(args, *a, **kw):
                zig = os.environ.get('Z72_TEST_ZIG')
                if zig and str(args[0]) in ('clang', 'ld.lld.exe', 'ld.lld'):
                    compiler = args[0]=='clang'
                    args = [zig, 'clang' if compiler else 'ld.lld', *args[1:]]
                    if compiler:
                        args += ['-isystem', str(Path(zig).parent/'lib/include')]
                return run(args, *a, **kw)
            with patch.object(subprocess, 'run', llvm):
                cls.packed, cls.report = module.build(source,raw_source,wave_source, SDK/'core/runtime.c', sdk_dir=SDK,
                    include_dirs=(*SDK_INCLUDE_DIRS, directory, ROOT/'extensions/plugins/screenshots'))

    def setUp(self):
        self.u=Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        for address,size in [(0x10300000,0x500000),(0x10500000,0x200000),
                             (0x50000000,0x400000),(0xb1d60000,0x10000),(0xb2b70000,0x10000),(0x16000000,0xda0000),(0x10940000,0x2000),(0xb1800000,0x100000),(0xb1f70000,0x10000),(0xb2300000,0x300000),(0xb3000000,0x200000),
                             (0xb4000000,0xd00000),(0xbd200000,0x500000),
                             (0xce000000,0x500000),(0x40000000,0x1000)]:
            # Native code ranges overlap; map their union once.
            if address==0x10500000: continue
            self.u.mem_map(address,size)
        image=bytearray(self.packed[64:64+self.report['image_bytes']])
        for offset in self.report['relocations']:
            struct.pack_into('<I',image,offset,struct.unpack_from('<I',image,offset)[0]+0xb3000000)
        self.u.mem_write(0xb3000000,bytes(image))
        self.files={}
        self.directories={'B:\\EXTENSIONS'}
        self.objects={}
        self.fs_calls=[]
        self.handles={}
        self.allocations=[];self.frees=[];self.writes=[];self.created=[];self.removed=[]
        self.alias=0xce000000
        self.width,self.height=720,480
        self.index,self.current_index=7,7
        self.lookup_ok=True;self.allocation_ok=True;self.short_write=False
        self.close_error=False;self.rename_error=False;self.mkdir_error=False
        self.create_error=False;self.write_error=False
        self.start_error=False;self.descriptor_ok=True;self.task_creations=0
        self.metadata_change=False;self.size_calls=0
        self.stat_error={}
        self.begin_capture_on_write=False;self.forwarded_frames=0;self.erase_on_forward=False
        self.time=100;self.clock_step=0;self.lock_view_on_clock=False
        self.auto_frames=[];self.pixel_guard=None;self.pixel_af=True;self.pixel_time=0;self.mutate_frame=0;self.mutate_count=0;self.pixel_events=0
        self.date_ok=False;self.date_year=2026;self.reserve_zero=False;self.reserve_ok=True;self.jpeg_open_ok=True;self.jpeg_write_ok=True
        self.next_dcf_number=5
        self.jpeg_close_ok=True;self.jpeg_metadata_ok=True;self.reservations=[];self.cancelled_ids=[]
        self.image_notices=[];self.metadata_parsed=False;self.emit_image_notice=True;self.refuse_popup=False;self.refuse_popup_close=False
        self.native_jpegs={};self.native_objects={};self.jpeg_path='B:\\DCIM\\100NZ7_2\\DSC_0005.JPG'
        self.native_popup=False;self.popup_label=0;self.popup_id=1;self.popups=[];self.popup_closes=0
        self.put(0xb23f6a80,2)
        self.put(0xb181d3a4,1)
        self.put(0xb181d384,0xbd200000)
        self.put(0xb181da90,0)  # scene byte +1 is LCD 0
        self.u.mem_write(0xb1801000,struct.pack('<HH',self.width,self.height))
        # Native stock descriptor 1: preserve every field except its label.
        self.put(0x1094104c,0x62,0,0xffff,0xffff,0x80,0x273,0x275,0)
        self.packet=0xb1803000
        self.pixel_fixture()
        self.log_positions={};self.log_write_error=False
        self.put(0xb1808bf0,0x1620a900)
        self.u.mem_write(0xb1808bec,b'\x07')
        record=0x1620a900+7*24
        self.put(record,0xbd220000,0,0,0,0,0)
        self.u.mem_write(record+8,struct.pack('<BHH',7,0,0))
        self.u.mem_write(record+10,struct.pack('<HH',720,480))
        self.u.mem_write(0xce200000,b'\x00\x00\xff\xff'*(720*480))
        self.menu_fixture()

        def hook(u,address,size,_):
            a,b,c,d=(u.reg_read(reg) for reg in (UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3))
            if address in (0x104d3c00,0x104d3c04,0x104d3c90,0x104d3ef0,0x104d3ea4,
                           0x105beb2a,0x105bea78,0x105be9dc,0x105beb5a,0x105beb80):
                self.fs_calls.append(address)
            result=0
            if address==0x104d3c00:
                self.objects[a]=self.string(b)
            elif address==0x1038b47e:
                u.mem_write(0xb1f7a5ac,bytes(u.mem_read(self.packet,0x174)))
            elif address==0x104d3c04:
                name=self.objects[a]
                result=self.stat_error.get(name,0x043a0080 if name in self.files else 0x043a0084)
                if result==0x043a0080:
                    self.put(a+24,len(self.files[name]),0)
                    if b==2:self.log_positions[a]=0
            elif address==0x104d3d90:
                self.log_positions[a]=b;self.put(d,b);result=1
            elif address==0x104d3d42:
                name=self.objects[a];pos=self.log_positions[a]
                count=0 if self.log_write_error else c
                self.files[name][pos:pos+count]=u.mem_read(self.word(b+4),count)
                self.put(d,count);self.log_positions[a]+=count
                result=0x043a0080 if not self.log_write_error else 0x043a0081
            elif address==0x104d3c90:
                result=0x043a0080
            elif address==0x104d3ef0:
                result=int(self.string(a) in self.directories)
            elif address==0x104d3ea4:
                if not self.mkdir_error:
                    self.directories.add(self.string(a));result=0x043a0080
                else: result=0x043a0081
            elif address==0x105beb2a:
                name=self.string(a)
                self.assertNotIn(name,self.files,'must not truncate an existing file')
                if self.create_error: result=0xffffffff
                else:
                    self.files[name]=bytearray()
                    if not name.endswith('.LOG'):self.created.append(name)
                    result=10+len(self.handles);self.handles[result]=name
            elif address==0x105bea78:
                self.assertEqual(self.word(b),1)
                pointer,capacity=self.word(b+4),self.word(b+8)
                self.assertEqual(capacity,c)
                self.assertLessEqual(c,65536)
                count=0 if self.write_error else c-1 if self.short_write else c
                if self.write_error: result=1
                self.files[self.handles[a]].extend(u.mem_read(pointer,count))
                self.writes.append(count);self.put(d,count)
                if self.begin_capture_on_write: self.put(0xb23f6a80,3)
            elif address==0x105be9dc:
                result=1 if self.close_error else 0
            elif address==0x105beb5a:
                source,target=self.string(a),self.string(b)
                if self.rename_error or target in self.files: result=1
                else: self.files[target]=self.files.pop(source)
            elif address==0x105beb80:
                name=self.string(a)
                self.assertTrue(name.endswith(('.TMP','.JPG')))
                self.removed.append(name);self.files.pop(name,None)
            elif address==0x10635146:
                self.size_calls+=1
                if self.metadata_change and self.size_calls>=2:
                    self.put(0xb181d384,0xbd210000)
                result=0xb1801000
            elif address==0x1056a090:
                self.assertEqual(b,self.width|(self.height<<16))
                self.assertEqual(c,0)
                self.put(d,self.index);result=int(self.lookup_ok)
            elif address==0x1056a0da:
                result=self.current_index
            elif address==0x103c5a7a:
                result=0xce200000 if a==0xbd220000 else self.alias
            elif address==0x1034fe30:
                self.allocations.append(a)
                result=(0xb4000003 if len(self.allocations)==1 else 0xb4800003) if self.allocation_ok else 0
            elif address==0x1034fe7e:
                self.assertIn(a,(0xb4000003,0xb4800003));self.frees.append(a)
            elif address==0x1034f9ec:
                self.assertLessEqual(b,65536)
            elif address==0x103d3dfe:
                result=0xb1802000 if self.descriptor_ok else 0
            elif address==0x103dc46a:
                self.task_creations+=1
                self.assertEqual(u.mem_read(c,1)[0],1)
                self.assertEqual(self.word(c+8),8192)
                self.put(a,1)
            elif address==0x103606de:
                result=int(self.start_error)
            elif address==0x10360fac:
                u.mem_write(a,bytes(u.mem_read(b,c)));result=a
            elif address==0x103dbfd6:
                if self.date_ok:
                    u.mem_write(b,struct.pack('<H5BxH2x',self.date_year,12,11,12,34,56,0));result=1
            elif address==0x10509b5a:
                u.mem_write(a,bytes(8));result=0
            elif address==0x10507990:
                sp=u.reg_read(UC_ARM_REG_SP);spec=self.word(sp);out=self.word(sp+4)
                self.assertEqual((a,b),(ord(self.drive)-ord('A'),2))
                self.assertEqual(self.word(spec),1);self.assertEqual(self.word(spec+8),0)
                self.assertGreater(self.word(spec+16),1000)
                self.reservations.append((a,self.word(spec+16)))
                number=self.next_dcf_number
                self.jpeg_path=self.jpeg_path[:-8]+f'{number:04}.JPG'
                id=(a<<29)|(100<<19)|(number<<5)
                if self.reserve_ok:self.next_dcf_number+=1
                self.put(out,1,1,id,0,0,0,0);result=0x043a0080 if self.reserve_ok else 0 if self.reserve_zero else 0x043a0089
            elif address==0x105094e4:
                result=1
            elif address==0x10567c08:
                result=0xb1805000;self.native_objects[result]=a
            elif address==0x10567f60:
                result=0xb1806000;u.mem_write(result,self.jpeg_path.encode()+b'\0')
            elif address==0x10567cae:
                if self.jpeg_open_ok:
                    self.files[self.jpeg_path]=bytearray();self.native_jpegs[a]=self.jpeg_path
                    result=0x043a0080
                else:result=0x043a0089
            elif address==0x10567dac:
                count=c if self.jpeg_write_ok else c-1
                self.files[self.native_jpegs[a]].extend(u.mem_read(self.word(b+4),count))
                self.put(d,count);result=0x043a0080
            elif address==0x104ef466:
                self.assertIn(a,self.native_objects);result=0 if self.jpeg_close_ok and b==0 else 3
                self.metadata_parsed=False
                if result==0 and self.emit_image_notice:
                    payload=0xb1806200;self.put(payload,self.word(c),1,0,0,0)
                    # The real finalizer synchronously invokes the SDK observer.
                    # Enter its compiled client with a disjoint nested stack.
                    saved=u.context_save()
                    u.reg_write(UC_ARM_REG_R0,0x041f0002);u.reg_write(UC_ARM_REG_R1,payload)
                    u.reg_write(UC_ARM_REG_SP,u.reg_read(UC_ARM_REG_SP)-0x1000)
                    u.reg_write(UC_ARM_REG_LR,0x40000001)
                    u.emu_start(self.symbol('test_defer_image')|1,0x40000000,count=100000)
                    self.assertEqual(u.reg_read(UC_ARM_REG_R0),1)
                    u.context_restore(saved)
            elif address in (0x1056788a,0x10567ffe):
                pass
            elif address==0x1055e1a0:
                result=int(self.jpeg_metadata_ok);self.metadata_parsed=bool(result)
            elif address==0x106d2f6c:
                self.assertTrue(self.metadata_parsed)
                self.image_notices.append((a,self.word(b)))
            elif address==0x105070fc:
                self.cancelled_ids.append(a)
            elif address==0x10712c24:
                result=int(self.native_popup)
            elif address==0x106355a0:
                result=0
            elif address==0x1071259e:
                result=self.popup_id
            elif address==0x10711bac:
                self.assertEqual(a,1);self.assertEqual(b,self.word(c))
                self.assertEqual(self.word(u.reg_read(UC_ARM_REG_SP)),0)  # native no-abort form
                self.assertEqual(bytes(u.mem_read(c+4,28)),bytes(u.mem_read(0x10941050,28)))
                if not self.refuse_popup:
                    self.native_popup=True;self.popup_label=self.word(c);self.popup_id=b;self.popups.append(self.popup_label)
            elif address==0x107125a4:
                self.popup_closes+=1
                if not self.refuse_popup_close:self.native_popup=False
            elif address==0x104d756e:
                self.forwarded_frames+=1
                if self.erase_on_forward:u.mem_write(0x50000000,bytes(720*480))
                result=0x56
            elif address==0x103dc538:
                self.time+=a
                if self.auto_frames:
                    route,frame=self.auto_frames.pop(0)
                    u.reg_write(UC_ARM_REG_R0,route);u.reg_write(UC_ARM_REG_R1,0);u.reg_write(UC_ARM_REG_R2,frame)
                    u.reg_write(UC_ARM_REG_PC,self.symbol('test_owned_frame')|1)
                    return  # simulate display task during native input-task yield
                result=0
            elif address==0x1062e59c:
                result=self.time & 0xffffffff;self.time+=self.clock_step
                if self.lock_view_on_clock:
                    self.put(self.symbol('view_lock'),1);self.lock_view_on_clock=False
            else:
                self.fail(f'Unexpected native boundary {address:#x}')
            u.reg_write(UC_ARM_REG_R0,result)
            u.reg_write(UC_ARM_REG_PC,u.reg_read(UC_ARM_REG_LR))
        self.u.hook_add(UC_HOOK_CODE,hook,begin=0x10300000,end=0x10800000)

        def pixels(u,access,address,size,value,unused):
            if address!=0x50000000:return
            self.pixel_events+=1
            self.time+=self.pixel_time
            if self.pixel_guard is not None:
                self.put(0xb23f7edc,int(self.pixel_af));self.put(0xb18698f4,int(self.pixel_af))
                self.put(0xb23f6a80,4 if self.pixel_guard&4 else 2)
                self.u.mem_write(0xb23f6a81,bytes([1 if self.pixel_guard&8 else 0]))
                if self.pixel_guard&2:self.put(0xb18698e8,1)
                if self.pixel_guard&1:self.put(0xb25519b8,1)
                if self.pixel_guard&16:self.put(self.symbol('test_capture_owned'),1)
                if self.pixel_guard&32:self.u.mem_write(0xb1869364,b'\x01')
            if self.mutate_count:
                self.put(self.mutate_frame+0x6c,self.word(self.mutate_frame+0x6c)+1)
                self.mutate_count-=1
        self.u.hook_add(UC_HOOK_MEM_READ,pixels,begin=0x50000000,end=0x50000000)

    def put(self,address,*values):
        self.u.mem_write(address,struct.pack('<'+'I'*len(values),*values))
    def word(self,address):
        return struct.unpack('<I',self.u.mem_read(address,4))[0]
    def string(self,address):
        return bytes(self.u.mem_read(address,128)).split(b'\0',1)[0].decode('ascii')
    def symbol(self,name):
        return 0xb3000000+self.report['symbols'][name]
    def call(self,name,*args):
        for reg,value in zip((UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3),args):
            self.u.reg_write(reg,value)
        self.u.reg_write(UC_ARM_REG_SP,0xb31ff000)
        self.u.reg_write(UC_ARM_REG_LR,0x40000001)
        self.u.emu_start(self.symbol(name)|1,0x40000000,count=1500000000)
        self.assertEqual(self.u.reg_read(UC_ARM_REG_PC),0x40000000)
        return self.u.reg_read(UC_ARM_REG_R0)
    def pixel_fixture(self):
        # Camera run 1 established top-down rows: top red, bottom blue.
        self.u.mem_write(self.alias,b'\x11\x22\x33\xff'*(self.width*self.height))
        self.u.mem_write(self.alias,b'\xff\x00\x00\xff'*self.width)
        self.u.mem_write(self.alias+4*self.width*(self.height-1),b'\x00\x00\xff\xff'*self.width)
    def menu_fixture(self,bottom_up=False):
        self.u.mem_write(0xce200000,b'\x00\x00\xff\xff'*(720*480))
        self.u.mem_write(0xce200000+(720*479*4 if bottom_up else 0),b'\xff\x00\x00\xff'*720)
    def arm(self,drive='B'):
        self.drive=drive
        self.u.mem_write(self.symbol('test_drive'),drive.encode())
        self.files[f'{drive}:\\EXTENSIONS\\SHOT.ON']=b''
        self.directories.add(f'{drive}:\\EXTENSIONS')
        self.call('test_prepare');self.call('test_load');self.call('test_install')
        # GUI regressions model an unavailable frame hook, not fake expiry.
        # view_fixture enables it and schedules actual compiled callbacks.
        self.put(self.symbol('view_hook'),0)
    def input(self,mask):
        self.put(self.packet+4,mask)
        before=bytes(self.u.mem_read(self.packet,16))
        self.call('test_input',self.packet)
        self.assertEqual(bytes(self.u.mem_read(self.packet,16)),before)
    def press(self):
        self.time+=6000;self.input(0);self.input(0x4000);self.input(0x204000)
    def bitmaps(self):
        return {name:data for name,data in self.files.items() if name.endswith('.BMP')}
    def log_text(self,include_gui=False):
        text=''.join(bytes(data).decode('ascii') for name,data in self.files.items() if name.endswith('.LOG'))
        return text if include_gui else ''.join(line+'\r\n' for line in text.splitlines() if 'src=gui ' not in line and 'src=canvas ' not in line)

    def test_no_marker_or_marker_on_other_card_creates_no_worker_or_output(self):
        self.files['A:\\EXTENSIONS\\SHOT.ON']=b''
        self.call('test_prepare');self.call('test_load');self.call('test_install')
        self.press();self.call('test_step')
        self.call('test_notice_update')
        self.assertEqual(self.task_creations,0)
        self.assertEqual(self.created,[])
        self.assertEqual(self.popups,[]);self.assertEqual(self.allocations,[])
        self.assertEqual(self.call('test_status'),0)
        self.put(self.packet+4,0x204000);self.put(self.packet+16,0x204000)
        self.call('test_raw_stage');self.call('test_late_input',self.packet);self.call('test_step')
        self.assertEqual(self.call('test_saved'),0);self.assertEqual(self.log_text(),'')
        self.assertEqual(self.word(self.symbol('raw_packets')),0)

    def test_fresh_pair_only_one_capture_per_hold_and_valid_lcd_bitmap(self):
        self.arm()
        self.input(0x204000);self.call('test_step')  # held at startup is ignored
        self.assertEqual(self.created,[])
        for mask in (0,0x4000,0,0x200000,0):
            self.input(mask);self.call('test_step')
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),2)
        payload=self.bitmaps()['B:\\EXTENSIONS\\SHOTS\\Z72S0001.BMP']
        with Image.open(BytesIO(payload)) as image:
            self.assertEqual(image.size,(720,480))
            self.assertEqual(image.convert('RGBA').getpixel((0,0)),(255,0,0,255))
            self.assertEqual(image.convert('RGBA').getpixel((0,479)),(0,0,255,255))
        self.assertEqual(struct.unpack_from('<i',payload,22)[0],-480)
        self.assertEqual(len(payload),122+720*480*4)
        self.input(0x204000);self.call('test_step')
        self.assertEqual(len(self.bitmaps()),1)
        self.assertEqual(self.frees,[])
        self.assertEqual(len(self.allocations),1)

    def test_module_cfb_drive_and_existing_bmp_and_tmp_names_are_preserved(self):
        self.arm('A')
        first='A:\\EXTENSIONS\\SHOTS\\Z72S0001.BMP'
        second='A:\\EXTENSIONS\\SHOTS\\Z72S0002.TMP'
        self.files[first]=b'old bmp';self.files[second]=b'old temp'
        self.press();self.call('test_step')
        self.assertEqual(self.files[first],b'old bmp')
        self.assertEqual(self.files[second],b'old temp')
        self.assertIn('A:\\EXTENSIONS\\SHOTS\\Z72S0003.BMP',self.bitmaps())
        self.assertTrue(all(name.startswith('A:\\EXTENSIONS\\SHOTS\\') for name in self.created))

    def test_evf_supported_dimensions_and_larger_allocation(self):
        self.width,self.height=1280,960
        self.u.mem_write(0xb1801000,struct.pack('<HH',self.width,self.height))
        self.put(0xb181d3a4,4);self.u.mem_write(0xb181da91,b'\x02')
        self.pixel_fixture();self.arm();self.press();self.call('test_step')
        payload=next(iter(self.bitmaps().values()))
        self.assertEqual(struct.unpack_from('<ii',payload,18),(720,-480))
        self.assertEqual(len(payload),122+720*480*4)
        self.assertEqual(self.call('test_status'),2)

    def test_output_change_after_confirmation_keeps_original_snapshot(self):
        self.arm();self.press();self.put(0xb181d3a4,4)
        self.call('test_step')
        self.assertEqual(self.call('test_status'),2)
        self.assertEqual(len(self.allocations),1)
        self.assertEqual(len(self.bitmaps()),1)

    def test_surface_change_during_copy_cancels_and_reuses_buffer(self):
        self.arm();self.metadata_change=True
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),3)
        self.assertEqual(self.created,[])
        self.assertEqual(len(self.allocations),1)
        self.assertEqual(self.frees,[])

    def test_invalid_geometry_or_failed_surface_lookup_refused(self):
        self.arm();self.lookup_ok=False
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),3)
        self.lookup_ok=True
        self.u.mem_write(0xb1801000,struct.pack('<HH',721,480))
        self.press();self.call('test_step')
        self.assertEqual(self.created,[])
        self.assertEqual(len(self.allocations),1)

    def test_allocator_failure_leaves_no_file(self):
        self.allocation_ok=False;self.arm()
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),4)
        self.assertEqual(self.created,[])
        self.assertEqual(self.frees,[])

    def test_short_write_close_or_rename_error_removes_only_own_temporary(self):
        self.arm()
        for attribute in ('short_write','close_error','rename_error'):
            setattr(self,attribute,True)
            self.press();self.call('test_step')
            self.assertEqual(self.call('test_status'),6)
            self.assertEqual(self.bitmaps(),{})
            self.assertFalse(any(name.endswith('.TMP') for name in self.files))
            setattr(self,attribute,False)
        self.assertEqual(len(self.allocations),1)
        self.assertEqual(self.frees,[])

    def test_unknown_file_status_refuses_create_instead_of_treating_as_missing(self):
        self.arm()
        self.stat_error['B:\\EXTENSIONS\\SHOTS\\Z72S0001.BMP']=0x043a0081
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),6)
        self.assertEqual(self.created,[])
        self.assertEqual(self.frees,[])

    def test_full_namespace_and_directory_failure(self):
        self.arm();self.call('test_last_number')
        self.files['B:\\EXTENSIONS\\SHOTS\\Z72S9999.BMP']=b'keep'
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),5)
        self.mkdir_error=True
        self.directories.discard('B:\\EXTENSIONS\\SHOTS')
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),6)
        self.assertEqual(self.created,[])

    def test_task_start_failure_disarms_and_does_not_queue(self):
        self.start_error=True;self.arm()
        self.assertEqual(self.call('test_status'),7)
        self.press();self.call('test_step')
        self.assertEqual(self.created,[])

    def test_busy_chord_is_dropped_without_overwriting_pending_output(self):
        self.arm();self.press()
        self.put(0xb181d3a4,4)
        self.press()
        self.assertEqual(self.call('test_pending_output'),1)
        self.assertEqual(self.word(self.symbol('dropped')),1)
        self.put(0xb181d3a4,1)
        self.call('test_step')
        self.assertEqual(self.call('test_saved'),1)
        self.call('test_step')
        self.assertEqual(self.call('test_saved'),1)

    def test_wrong_active_surface_is_refused(self):
        self.arm();self.put(0xb1824f0c,1);self.current_index=8
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),3)
        self.assertEqual(len(self.allocations),1)

    def test_unsupported_task_descriptor_does_not_create_worker(self):
        self.descriptor_ok=False;self.arm()
        self.assertEqual(self.call('test_status'),7)
        self.assertEqual(self.task_creations,0)

    def test_capture_full_press_movie_and_extension_owner_reject_chord(self):
        self.arm()
        for address,value in ((0xb23f6a80,3),(0xb23f6a80,0x102),
                              (0xb18698e8,1),(0xb25519b8,1),
                              (self.symbol('test_capture_owned'),1)):
            old=self.word(address);self.put(address,value)
            self.press();self.call('test_step')
            self.assertEqual(self.created,[])
            self.assertEqual(len(self.allocations),1)
            self.put(address,old)

    def test_capture_started_after_queue_or_during_write_cancels(self):
        self.arm();self.press();self.put(0xb23f6a80,3)
        self.time+=5001;self.call('test_step')
        self.assertEqual(self.call('test_status'),8)
        self.assertEqual(len(self.allocations),1)
        self.put(0xb23f6a80,2);self.begin_capture_on_write=True
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),8)
        self.assertEqual(len(self.writes),1)
        self.assertEqual(self.bitmaps(),{})
        self.assertFalse(any(name.endswith('.TMP') for name in self.files))
        self.assertEqual(self.frees,[])

    def test_idle_menus_and_playback_do_not_disable_capture(self):
        self.arm()
        for address in (0xb1824f0c,0xb1828174):
            self.put(address,1);self.press();self.call('test_step')
            self.assertEqual(self.call('test_status'),2)
            self.put(address,0)

    def test_write_protection_or_card_full_errors_leave_no_bitmap_and_reuse_buffer(self):
        self.arm();self.create_error=True
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),6)
        self.assertEqual(self.created,[])
        self.create_error=False;self.write_error=True
        self.press();self.call('test_step')
        self.assertEqual(self.call('test_status'),6)
        self.assertEqual(self.bitmaps(),{})
        self.assertFalse(any(name.endswith('.TMP') for name in self.files))
        self.assertEqual(len(self.allocations),1)
        self.assertEqual(self.frees,[])

    def test_fn_down_freezes_menu_before_af_on_exits_without_input_file_io(self):
        self.arm();self.fs_calls.clear()
        self.input(0);self.input(0x4000)
        self.assertEqual(self.call('test_status'),9)
        self.assertEqual(self.fs_calls,[])
        self.assertEqual(len(self.allocations),1)
        self.call('test_step')
        self.assertEqual(self.created,[])
        # Model AF-ON's native routing replacing the menu by shooting info.
        self.u.mem_write(self.alias,b'\x00\xff\x00\xff'*(720*480))
        self.time+=500;self.input(0x204000)
        self.assertEqual(self.fs_calls,[])
        self.call('test_step')
        with Image.open(BytesIO(next(iter(self.bitmaps().values())))) as image:
            self.assertEqual(image.convert('RGBA').getpixel((0,0)),(255,0,0,255))
            self.assertEqual(image.convert('RGBA').getpixel((0,479)),(0,0,255,255))
        self.assertEqual(bytes(self.u.mem_read(self.alias,4)),b'\x00\xff\x00\xff')

    def test_composite_straight_rgba_over_black_and_make_every_pixel_opaque(self):
        self.arm()
        pixels=bytes([200,100,50,128, 240,80,60,0, 20,40,60,255, 255,128,0,1])
        self.u.mem_write(self.alias,pixels)
        self.press();self.call('test_step')
        with Image.open(BytesIO(next(iter(self.bitmaps().values())))) as image:
            rgba=image.convert('RGBA')
            self.assertEqual([rgba.getpixel((x,0)) for x in range(4)],
                             [(100,50,25,255),(0,0,0,255),(20,40,60,255),(1,1,0,255)])
            self.assertEqual(rgba.getchannel('A').getextrema(),(255,255))
        self.assertEqual(bytes(self.u.mem_read(self.alias,len(pixels))),pixels)

    def test_fn_release_timeout_and_af_first_are_logged_without_bitmaps(self):
        self.arm();self.input(0)
        self.input(0x200000);self.input(0x204000);self.call('test_step')
        self.assertEqual(len(self.bitmaps()),0)
        self.input(0);self.input(0x4000);self.input(0);self.call('test_step')
        self.input(0x4000);self.time+=5001;self.call('test_step');self.call('test_step')
        self.assertEqual(self.call('test_status'),10)
        self.input(0x204000);self.call('test_step')
        self.assertEqual(len(self.bitmaps()),0)
        log=self.log_text()
        for reason in ('af_first','fn_released','confirm_timeout'):self.assertIn('result='+reason,log)
        self.assertEqual(len(log.splitlines()),3)

    def test_confirmation_deadline_is_wrap_safe_and_confirmed_release_still_saves(self):
        self.arm();self.time=0xfffffff0
        self.input(0);self.input(0x4000)
        self.time=(self.time+5000)&0xffffffff
        self.input(0x204000);self.input(0);self.call('test_step')
        self.assertEqual(self.call('test_status'),2)
        self.assertEqual(self.call('test_saved'),1)
        self.assertEqual(len(self.allocations),1)

    def decoded_playback(self):
        payload=bytes(self.files[self.jpeg_path])
        with Image.open(BytesIO(payload)) as image:
            image.load()
            self.assertIn(image.format,('JPEG','MPO'))
            self.assertEqual(image.layer[0][1:3],(2,1))  # match native main: 4:2:2
            self.assertEqual(image.getexif()[274],1)
            self.assertEqual(image.getexif()[271],'NIKON')
            self.assertEqual(image.getexif()[272],'NIKON Z 7_2')
            exif=image.getexif().get_ifd(0x8769)
            self.assertEqual((exif[0xa002],exif[0xa003]),image.size)
            self.assertEqual(exif[0xa001],1)
            self.assertEqual(exif[0x9003],'2026:12:11 12:34:56')
            self.assertNotIn(0x927c,exif)  # no fabricated MakerNote
            size=image.size;top=image.getpixel((0,0));bottom=image.getpixel((0,size[1]-1))
        tiff=12
        root=struct.unpack_from('<I',payload,tiff+4)[0]
        count=struct.unpack_from('<H',payload,tiff+root)[0]
        thumb_ifd=struct.unpack_from('<I',payload,tiff+root+2+12*count)[0]
        self.assertTrue(thumb_ifd)
        count=struct.unpack_from('<H',payload,tiff+thumb_ifd)[0]
        tags={}
        for n in range(count):
            tag,kind,count,value=struct.unpack_from('<HHII',payload,tiff+thumb_ifd+2+12*n)
            tags[tag]=value
        self.assertEqual(tags[0x103],6)
        thumbnail=payload[tiff+tags[0x201]:tiff+tags[0x201]+tags[0x202]]
        with Image.open(BytesIO(thumbnail)) as thumb:
            thumb.load();self.assertEqual(thumb.size,(160,120))
            self.assertEqual(thumb.layer[0][1:3],(2,1))  # DCF thumbnail: 4:2:2
            self.assertFalse(thumb.getexif())
        self.assertEqual(struct.unpack_from('>H',payload,4)[0],1032+len(thumbnail))
        return size,top,bottom

    def test_both_lcd_bmp_and_decodable_dcf_jpeg_with_thumbnail_are_saved(self):
        self.arm();self.date_ok=True
        self.press();self.call('test_step')
        self.assertEqual(len(self.bitmaps()),1)
        size,top,bottom=self.decoded_playback()
        self.assertEqual(size,(2160,1440))
        self.assertEqual(len(self.image_notices),1)
        self.assertIn('jnotice=1',self.log_text())
        # Native 4:2:2 retains vertical colour detail.
        self.assertGreater(top[0],top[2]+50);self.assertGreater(bottom[2],bottom[0]+50)
        self.assertEqual(self.call('test_notice_pending'),1)
        self.assertEqual(self.call('test_jpeg_status'),4)
        self.assertEqual(self.reservations[0][1],len(self.files[self.jpeg_path]))
        self.assertEqual(self.frees,[])
        self.assertEqual(len(self.allocations),1)
        # MPF is an ordinary baseline primary JPEG plus independently decodable
        # VGA and Full-HD JPEGs, with TIFF-relative offsets after Exif insertion.
        with Image.open(BytesIO(self.files[self.jpeg_path])) as image:
            self.assertEqual(image.n_frames,3)
            for frame,size in ((1,(640,424)),(2,(1620,1080))):
                image.seek(frame);image.load();self.assertEqual(image.size,size)
                self.assertEqual(image.layer[0][1:3],(2,1))
            self.assertGreater(image.getpixel((810,0))[0],200)
            self.assertGreater(image.getpixel((810,1079))[2],200)
        self.assertLess(len(self.files[self.jpeg_path]),1024*1024)

    def test_small_jpeg_has_padding_and_uses_loading_card(self):
        self.arm('A');self.date_ok=True;self.jpeg_path='A:\\DCIM\\100NZ7_2\\DSC_0005.JPG'
        self.assertEqual(self.call('test_playback_small'),1)
        self.assertEqual(self.decoded_playback()[0],(96,48))
        self.assertEqual(self.reservations[0][0],0)

    def test_jpeg_failure_preserves_bmp_and_cleans_only_its_new_jpeg(self):
        self.arm();self.date_ok=True
        bmp='B:\\EXTENSIONS\\SHOTS\\Z72S0001.BMP';self.files[bmp]=b'preserved BMP'
        for attr in ('reserve_ok','jpeg_open_ok','jpeg_write_ok','jpeg_close_ok','jpeg_metadata_ok'):
            setattr(self,attr,False)
            self.assertEqual(self.call('test_playback_small'),0,attr)
            self.assertNotIn(self.call('test_jdetail'),(0,1,0x043a0080))
            self.assertEqual(self.files[bmp],b'preserved BMP')
            self.assertNotIn(self.jpeg_path,self.files)
            setattr(self,attr,True)
        self.assertEqual(self.image_notices,[])
        self.assertEqual(len(self.cancelled_ids),4)
        self.assertEqual(self.frees,[])

    def test_existing_jpeg_or_nef_is_never_opened_removed_or_overwritten(self):
        self.arm();self.date_ok=True
        for path in (self.jpeg_path,self.jpeg_path[:-3]+'NEF'):
            self.next_dcf_number=5
            self.files[path]=b'original photo'
            self.assertEqual(self.call('test_playback_small'),0)
            self.assertEqual(self.files[path],b'original photo')
            self.assertEqual(self.native_jpegs,{})
            self.assertEqual(self.removed,[])
            self.files.pop(path)
        self.assertEqual(len(self.cancelled_ids),2)

    def test_partial_success_notice_is_shown_after_save_and_never_captured(self):
        self.arm();self.call('test_bind_notices');self.press();self.call('test_step')
        self.assertEqual(self.call('test_notice_pending'),3)  # clock unavailable: BMP retained
        payload=bytes(next(iter(self.bitmaps().values())))
        self.assertEqual(self.popups,[])
        self.call('test_notice_update');self.assertEqual(self.popups,[4002])
        self.input(0);self.input(0x4000);self.input(0x204000);self.call('test_step')
        self.assertEqual(len(self.bitmaps()),1)
        self.time+=1499;self.call('test_notice_update');self.assertEqual(self.popup_closes,0)
        self.time+=1;self.call('test_notice_update');self.assertEqual(self.popup_closes,1)
        self.assertEqual(payload,bytes(next(iter(self.bitmaps().values()))))
        # Do not copy residual GUI pixels during the post-dismiss repaint window.
        self.time+=50;self.input(0);self.input(0x4000);self.input(0x204000);self.call('test_step')
        self.assertEqual(len(self.bitmaps()),1)
        self.time+=151;self.input(0);self.input(0x4000);self.input(0x204000);self.call('test_step')
        self.assertEqual(len(self.bitmaps()),2)

    def test_notices_do_not_replace_or_dismiss_foreign_native_messages(self):
        self.arm();self.call('test_bind_notices');self.press();self.call('test_step')
        self.native_popup=True;self.popup_label=123
        self.call('test_notice_update');self.assertEqual(self.popups,[])
        self.native_popup=False;self.call('test_notice_update');self.assertEqual(self.popups,[4002])
        self.popup_label=self.popup_id=123;self.time+=1600;self.call('test_notice_update')
        self.assertEqual(self.popup_closes,0)

    def test_bmp_failure_gets_failure_notice_without_jpeg_attempt(self):
        self.arm();self.mkdir_error=True;self.call('test_bind_notices')
        self.press();self.call('test_step');self.call('test_notice_update')
        self.assertEqual(self.popups,[4001]);self.assertEqual(self.reservations,[])

    def test_confirmed_unsupported_surface_shows_failure_but_fn_alone_does_not(self):
        self.arm();self.lookup_ok=False;self.call('test_bind_notices')
        self.input(0);self.input(0x4000);self.call('test_notice_update')
        self.assertEqual(self.popups,[])
        self.input(0x204000);self.call('test_notice_update')
        self.assertEqual(self.popups,[4001]);self.assertEqual(self.created,[])

    def test_jpeg_workspace_exhaustion_keeps_existing_bmp(self):
        self.arm();self.date_ok=True;self.allocation_ok=False
        bmp='B:\\EXTENSIONS\\SHOTS\\Z72S0001.BMP';self.files[bmp]=b'preserved BMP'
        self.assertEqual(self.call('test_playback_max_workspace'),0)
        self.assertEqual(self.call('test_jpeg_status'),2)
        self.assertEqual(self.call('test_jdetail'),0x1004)
        self.assertEqual(self.files[bmp],b'preserved BMP');self.assertEqual(self.reservations,[])

    def test_successive_native_ids_keep_prior_photos_and_current_prefix(self):
        self.arm();self.date_ok=True;self.jpeg_path='B:\\DCIM\\100NZ7_2\\ABC_0005.JPG'
        old='B:\\DCIM\\100NZ7_2\\ABC_0004.NEF';self.files[old]=b'original photo'
        self.assertEqual(self.call('test_playback_small'),1)
        first=self.jpeg_path;content=bytes(self.files[first])
        self.assertEqual(self.call('test_playback_small'),1)
        self.assertTrue(self.jpeg_path.endswith('ABC_0006.JPG'))
        self.assertEqual(self.next_dcf_number,7)
        self.assertEqual(bytes(self.files[first]),content);self.assertEqual(self.files[old],b'original photo')

    def test_physical_bridge_freezes_selected_menu_before_live_delivery_four_times(self):
        self.arm()
        for n in range(4):
            self.time+=6000;self.put(0xb1824f0c,1)
            self.put(self.packet+4,0);self.put(self.packet+16,0);self.call('test_raw_stage')
            self.fs_calls.clear()
            self.put(self.packet+4,0x4000);self.put(self.packet+16,0x4000)
            before=bytes(self.u.mem_read(self.packet,0x174));self.call('test_raw_stage')
            self.assertEqual(self.fs_calls,[])
            self.assertEqual(bytes(self.u.mem_read(self.packet,0x174)),before)
            # Nikon closes the menu before the old APPLV observer gets the event.
            self.put(0xb1824f0c,0)
            self.u.mem_write(self.alias,b'\x00\xff\x00\xff'*(720*480))
            self.call('test_late_input',self.packet)
            self.time+=2000  # old 1.5 s confirmation window would reject this
            self.put(self.packet+4,0x204000);self.put(self.packet+16,0x200000)
            self.call('test_raw_stage');self.call('test_late_input',self.packet)
            self.assertEqual(self.fs_calls,[])
            self.call('test_step')
            payload=self.bitmaps()[f'B:\\EXTENSIONS\\SHOTS\\Z72S{n+1:04}.BMP']
            with Image.open(BytesIO(payload)) as image:
                self.assertEqual(image.convert('RGBA').getpixel((0,0)),(255,0,0,255))
                self.assertEqual(image.convert('RGBA').getpixel((0,479)),(0,0,255,255))
        lines=self.log_text().splitlines();self.assertEqual(len(lines),4)
        for line in lines:
            for item in ('src=raw','result=bmp_only','menu=1','kind=1','canvas=7','confirm_ms=2000'):
                self.assertIn(item,line)
        self.assertEqual(self.call('test_saved'),4)
        self.assertEqual(len(self.allocations),1)

    def test_simultaneous_fresh_chord_with_native_press_bits_is_accepted(self):
        self.arm();self.put(0xb1824f0c,1)
        self.put(self.packet+4,0x204000);self.put(self.packet+16,0x204000)
        self.call('test_raw_stage');self.call('test_step')
        self.assertEqual(self.call('test_saved'),1)
        self.assertIn('confirm_ms=0',self.log_text())

    def test_run3_attempt_sequence_phase4_menu_before_phase2_confirmation(self):
        # Camera-run-3 event metadata, not camera pixels or a captured log file.
        # Menu and shooting surfaces deliberately contain different colours.
        attempts=[(101530,1,4,4,1,200),(120991,1,4,4,1,200),
                  (124301,4,4,2,1,1475),(128847,1,4,4,1,200),
                  (139746,1,4,4,1,200),(142058,4,4,2,1,None),
                  (143413,4,4,2,1,42),(147364,4,1,4,1,200),
                  (156135,4,4,5,0,None)]
        self.arm();self.call('test_bind_notices')
        def raw(mask,pressed=0):
            self.put(self.packet+4,mask);self.put(self.packet+16,pressed)
            self.call('test_raw_stage')
        for index,(time,menu,pb,phase,output,delay) in enumerate(attempts,1):
            self.time=time;raw(0)
            self.put(0xb1824f0c,menu);self.put(0xb1828174,pb);self.menu_fixture()
            self.put(0xb23f6a80,phase);self.put(0xb181d3a4,output)
            # id 4: feedback from the preceding save is still actually owned.
            # Other attempts model a native dismissal without our GUI callback.
            if index!=4:self.native_popup=False
            if delay is None:raw(0x200000,0x200000)
            self.fs_calls.clear();raw(0x204000 if delay is None else 0x4000,0x4000)
            self.assertEqual(self.fs_calls,[])
            if delay is not None:
                if index==4:
                    self.assertTrue(self.native_popup)
                    self.call('test_notice_update')
                    self.assertFalse(self.native_popup)
                # Native handling closes the menu/playback and changes the live
                # layer AFTER the producer copied the selected camera GUI.
                self.put(0xb1824f0c,4);self.put(0xb1828174,4)
                self.put(0xb23f6a80,2)
                self.u.mem_write(self.alias,b'\x00\xff\x00\xff'*(720*480))
                self.time+=delay;raw(0x204000,0x200000)
                self.assertEqual(self.fs_calls,[])
            else:
                self.put(0xb23f6a80,2)  # only the worker may now flush the refusal
            self.call('test_step');self.call('test_notice_update')
        lines=[dict(field.split('=',1) for field in line.split())
               for line in self.log_text().splitlines()]
        self.assertEqual(len(lines),9)
        self.assertEqual(len(self.bitmaps()),7)
        self.assertEqual(sum(name.endswith('.JPG') for name in self.files),0)
        for index,line in enumerate(lines,1):
            self.assertEqual(int(line['id']),index)
            if index in (6,9):
                self.assertEqual(line['result'],'af_first');continue
            self.assertEqual(line['result'],'bmp_only')
            self.assertEqual(int(line['menu']),attempts[index-1][1])
            self.assertEqual(int(line['phase']),attempts[index-1][3])
            self.assertEqual(line['guard_fn'],'4' if index in (1,2,4,5,8) else '0')
            self.assertEqual(line['guard_af'],'0')
            self.assertEqual(line['canvas'],'7')
            self.assertEqual(line['kind'],'2' if index==8 else
                             '1' if index in (1,2,4,5) else '0')
            if index in (1,2,4,5,8):
                path=f"B:\\EXTENSIONS\\SHOTS\\Z72S{int(line['number']):04}.BMP"
                with Image.open(BytesIO(self.files[path])) as image:
                    self.assertEqual(image.convert('RGBA').getpixel((0,0)),(255,0,0,255))
                    self.assertEqual(image.convert('RGBA').getpixel((0,479)),(0,0,255,255))

    def test_phase4_ui_exception_keeps_other_capture_and_storage_guards(self):
        self.arm();self.put(0xb1824f0c,1)
        for phase,busy,movie,sw2,owner in ((6,0,0,0,0),(4,1,0,0,0),
                (4,0,1,0,0),(4,0,0,1,0),(4,0,0,0,1)):
            self.put(0xb23f6a80,phase|(busy<<8))
            self.put(0xb25519b8,movie);self.put(0xb18698e8,sw2)
            self.put(self.symbol('test_capture_owned'),owner)
            self.input(0);self.input(0x4000);self.input(0x204000)
            self.assertEqual(self.call('test_status'),1)
            self.assertEqual(self.bitmaps(),{})
        self.put(0xb25519b8,0);self.put(0xb18698e8,0)
        self.put(self.symbol('test_capture_owned'),0);self.put(0xb23f6a80,4)
        self.fs_calls.clear()
        self.input(0);self.input(0x4000);self.input(0x204000)
        self.call('test_step');self.assertEqual(self.fs_calls,[])
        self.assertEqual(self.bitmaps(),{});self.assertEqual(self.log_text(),'')
        # A frozen UI frame waits for release-ready phase 2 before any I/O.
        self.put(0xb23f6a80,2);self.call('test_step')
        self.assertEqual(len(self.bitmaps()),1)

    def test_closed_state4_displays_notice_and_native_dismissal_does_not_block_fn(self):
        self.arm();self.call('test_bind_notices')
        self.put(0xb1824f0c,4);self.put(0xb1828174,4)
        self.press();self.call('test_step');self.call('test_notice_update')
        self.assertEqual(self.popups,[4002])
        self.native_popup=False  # Nikon dismissed it, no intervening GUI tick
        self.input(0);self.input(0x4000);self.input(0x204000);self.call('test_step')
        self.assertEqual(len(self.bitmaps()),2)
        self.assertNotIn('result=notice_busy',self.log_text())

    def test_confirmed_snapshot_waits_out_transient_capture_busy(self):
        self.arm();self.input(0);self.input(0x4000)
        self.put(0xb23f6a80,3);self.input(0x204000)
        self.call('test_step');self.assertEqual(self.bitmaps(),{})
        self.time+=4000;self.put(0xb23f6a80,2);self.call('test_step')
        self.assertEqual(self.call('test_saved'),1)
        self.assertIn('guard_af=4',self.log_text())

    def test_busy_timeout_logs_once_when_storage_becomes_safe_again(self):
        self.arm();self.press();self.put(0xb23f6a80,3);self.time+=5001
        self.call('test_step');self.call('test_step')
        self.assertEqual(self.bitmaps(),{});self.assertEqual(self.log_text(),'')
        self.put(0xb23f6a80,2);self.call('test_step');self.call('test_step')
        lines=self.log_text().splitlines();self.assertEqual(len(lines),1)
        self.assertIn('result=busy_timeout',lines[0]);self.assertIn('guard_save=4',lines[0])

    def test_busy_after_confirmation_is_retained_in_successful_attempt_log(self):
        self.arm();self.press();self.put(0xb23f6a80,3)
        self.call('test_step');self.assertEqual(self.bitmaps(),{})
        self.time+=250;self.put(0xb23f6a80,2);self.call('test_step')
        self.assertEqual(self.call('test_saved'),1)
        self.assertIn('guard_af=0',self.log_text());self.assertIn('guard_save=4',self.log_text())

    def test_late_only_delivery_logs_refusal_instead_of_capturing_closed_menu(self):
        self.arm();self.input(0)  # an unrelated raw boot event is not proof of later Fn delivery
        self.put(self.packet+4,0);self.call('test_late_input',self.packet)
        self.put(self.packet+4,0x4000);self.call('test_late_input',self.packet);self.call('test_step')
        self.assertEqual(self.bitmaps(),{});self.assertIn('result=late_only',self.log_text())

    def test_logs_append_preserve_existing_sessions_and_recover_from_card_error(self):
        self.arm();old='B:\\EXTENSIONS\\SHOTS\\SHOT0001.LOG';self.files[old]=b'older session\r\n'
        self.log_write_error=True
        self.input(0);self.input(0x4000);self.input(0);self.call('test_step')
        self.assertEqual(self.word(self.symbol('log_errors')),1)
        self.assertEqual(self.word(self.symbol('log_written')),0)
        self.log_write_error=False;self.time+=1001;self.call('test_step')
        self.assertEqual(self.files[old],b'older session\r\n')
        self.assertEqual(self.word(self.symbol('log_written')),1)
        self.input(0x4000);self.input(0);self.call('test_step')
        self.assertEqual(self.word(self.symbol('log_written')),2)
        lines=self.log_text().splitlines();self.assertEqual(len(lines),3)
        self.assertEqual(sum('result=fn_released' in line for line in lines),2)

    def test_log_queue_is_bounded_and_reports_overflow(self):
        self.arm()
        for n in range(65):
            self.time+=6000;self.input(0x200000);self.input(0x204000);self.input(0)
        self.assertEqual(self.word(self.symbol('attempt_count')),65)
        self.assertEqual(self.word(self.symbol('log_dropped')),1)
        for n in range(16):self.call('test_flush')
        self.assertEqual(len(self.log_text().splitlines()),64)


    def test_popup_show_hide_and_missing_gui_are_logged_with_attempt_id(self):
        self.arm();self.call('test_bind_notices');self.put(0xb1824f0c,4);self.put(0xb1828174,4)
        self.press();self.call('test_step');self.call('test_notice_update')
        self.time+=1500;self.call('test_notice_update');self.call('test_step')
        log=self.log_text(True)
        for result,state in (('popup_shown',1),('popup_hidden',0)):
            line=next(line for line in log.splitlines() if f'result={result}' in line)
            self.assertIn('id=1 src=gui',line);self.assertIn(f'popup={state}',line)
            self.assertIn('plabel=4002',line)
        self.time+=6000;self.press();self.call('test_step')
        self.time+=5000;self.call('test_step')
        log=self.log_text(True)
        self.assertIn('result=popup_expired',log);self.assertIn('pdetail=128',log)

    def test_failed_popup_hide_keeps_visible_panel_out_of_next_snapshot(self):
        self.arm();self.call('test_bind_notices');self.press();self.call('test_step')
        self.call('test_notice_update');self.refuse_popup_close=True
        self.time+=1500;self.call('test_notice_update')
        self.input(0);self.input(0x4000);self.input(0x204000);self.call('test_step')
        self.assertEqual(len(self.bitmaps()),1)
        line=next(line for line in self.log_text(True).splitlines() if 'result=popup_hidden' in line)
        self.assertIn('popup=1',line);self.assertIn('result=notice_busy',self.log_text())

    def test_popup_links_to_saved_attempt_despite_new_busy_fn_attempt(self):
        self.arm();self.call('test_bind_notices');self.press()
        self.input(0);self.input(0x4000);self.input(0x204000)
        self.call('test_step');self.call('test_notice_update');self.call('test_step')
        self.assertIn('id=2 src=raw result=busy',self.log_text())
        self.assertIn('id=1 src=gui result=popup_shown',self.log_text(True))

    def test_native_popup_refusal_is_logged_and_retried_at_most_once(self):
        self.arm();self.call('test_bind_notices');self.refuse_popup=True
        self.press();self.call('test_step');self.call('test_notice_update')
        self.assertEqual(self.call('test_notice_pending'),3)
        self.time+=499;self.call('test_notice_update');self.call('test_step')
        self.assertEqual(self.log_text(True).count('result=popup_refused'),1)
        self.time+=1;self.call('test_notice_update');self.call('test_step')
        self.assertEqual(self.call('test_notice_pending'),0)
        self.assertEqual(self.log_text(True).count('result=popup_refused'),2)
        self.assertEqual(self.popups,[])

    def test_native_image_notice_is_not_invented_when_callback_is_absent(self):
        self.arm();self.date_ok=True;self.emit_image_notice=False
        self.assertEqual(self.call('test_playback_small'),1)
        self.assertEqual(self.image_notices,[])
        self.assertEqual(self.call('test_jpeg_notice_replayed'),0)

    def test_image_notice_defers_only_own_armed_id_and_copies_borrowed_payload(self):
        self.arm();self.put(self.symbol('jpeg_notice_id'),0x12340)
        payload=0xb1806200;self.put(payload,0x12360,1,0,0,0)
        self.assertEqual(self.call('test_defer_image',0x041f0002,payload),0)
        self.put(payload,0x12340,1,0,2026,12)
        self.assertEqual(self.call('test_defer_image',0x041f0002,payload),1)
        self.put(payload,0,0,0,0,0)
        self.assertEqual(self.word(self.symbol('jpeg_notice_payload')),0x12340)
        self.assertEqual(self.word(self.symbol('jpeg_notice_payload')+12),2026)
        self.put(self.symbol('armed'),0)
        self.assertEqual(self.call('test_defer_image',0x041f0002,payload),0)

    def test_run4_low_graphics_registry_phase4_menu_survives_close_before_write(self):
        self.arm()
        # Exact run-4 menu/playback/timestamp sequence, plus a phase-4 AF
        # transition to prove guard_save=4 does not discard frozen pixels.
        for n,(time,menu,pb) in enumerate(((5127,1,4),(20885,1,4),(23717,1,4),
                                         (26230,4,1),(28145,1,4))):
            self.time=time;self.input(0)
            self.put(0xb1824f0c,menu);self.put(0xb1828174,pb);self.menu_fixture();self.put(0xb23f6a80,4)
            self.fs_calls.clear();self.input(0x4000)
            self.assertEqual(self.fs_calls,[]);self.assertEqual(self.call('test_status'),9)
            self.put(0xb1824f0c,4);self.put(0xb1828174,4)
            self.input(0x204000);self.call('test_step')
            self.assertEqual(len(self.bitmaps()),n);self.assertEqual(self.fs_calls,[])
            self.put(0xb23f6a80,2);self.call('test_step')
            self.assertEqual(self.call('test_saved'),n+1)
        log=self.log_text(True)
        self.assertNotIn('src=canvas',log)  # successful captures need no registry dump
        self.assertEqual(self.log_text().count('result=bmp_only'),5)
        self.assertIn('kind=2',self.log_text())
        for item in ('guard_fn=4','guard_af=4','guard_save=4'):self.assertIn(item,log)
        candidates=[line for line in log.splitlines() if 'result=candidate' in line]
        self.assertEqual(len(candidates),0)
        for payload in self.bitmaps().values():
            with Image.open(BytesIO(payload)) as image:
                self.assertEqual(image.convert('RGBA').getpixel((0,0)),(255,0,0,255))
                self.assertEqual(image.convert('RGBA').getpixel((0,479)),(0,0,255,255))

    def test_invalid_registry_logs_pointer_without_native_lookup_or_dereference(self):
        self.arm();self.put(0xb1824f0c,1);self.put(0xb1808bf0,0x1620a901)
        self.input(0);self.fs_calls.clear();self.input(0x4000)
        self.assertEqual(self.fs_calls,[]);self.call('test_step')
        self.assertEqual(self.bitmaps(),{})
        self.assertIn('result=surface_refused',self.log_text())
        self.assertIn('detail=2',self.log_text())
        self.assertNotIn('src=canvas',self.log_text(True))
        self.assertNotIn('result=candidate',self.log_text(True))

    def test_registry_batches_are_bounded_and_do_not_truncate_attempt_lines(self):
        self.arm()
        for n in range(5):
            self.input(0);self.input(0x4000);self.input(0)
        for n in range(5):self.call('test_step')
        log=self.log_text(True)
        self.assertEqual(log.count('result=candidate'),0)
        self.assertEqual(len(self.log_text().splitlines()),5)
        self.assertNotIn('src=canvas',log)

    def test_run5_lcd_menu_and_info_rows_are_both_upright(self):
        self.arm()
        for kind in (0,1,2):
            self.put(0xb1824f0c,1 if kind==1 else 4);self.put(0xb1828174,1 if kind==2 else 4)
            self.menu_fixture();self.pixel_fixture()
            self.press();self.put(0xb1824f0c,4);self.put(0xb1828174,4);self.call('test_step')
            payload=self.bitmaps()[f'B:\\EXTENSIONS\\SHOTS\\Z72S{kind+1:04}.BMP']
            with Image.open(BytesIO(payload)) as image:
                self.assertEqual(image.convert('RGBA').getpixel((0,0)),(255,0,0,255))
                self.assertEqual(image.convert('RGBA').getpixel((0,479)),(0,0,255,255))
        self.assertNotIn('src=canvas',self.log_text(True))

    def test_run5_heap_exhaustion_still_writes_full_mpf_using_snapshot_tail(self):
        self.arm();self.date_ok=True;self.allocation_ok=False
        self.put(0xb1824f0c,1);self.put(0xb1828174,4);self.put(0xb23f6a80,4)
        self.input(0);self.input(0x4000)
        self.put(0xb1824f0c,4);self.put(0xb23f6a80,2);self.input(0x204000);self.call('test_step')
        self.assertEqual(self.call('test_jpeg_status'),4)
        self.assertEqual(self.call('test_jwork'),1)
        self.assertLess(self.call('test_jbytes'),4915322-1382522)
        self.assertEqual(len(self.allocations),1);self.assertEqual(self.frees,[])
        self.assertEqual(self.decoded_playback()[0],(2160,1440))
        with Image.open(BytesIO(self.files[self.jpeg_path])) as image:
            self.assertEqual(image.n_frames,3)
            image.seek(2);image.load();self.assertEqual(image.size,(1620,1080))
        self.assertEqual(len(self.bitmaps()),1);self.assertIn('result=saved',self.log_text())
        self.assertIn('jwork=1',self.log_text());self.assertNotIn('src=canvas',self.log_text(True))

    def test_capture_failure_keeps_default_canvas_dump_disabled(self):
        self.arm();self.lookup_ok=False
        self.input(0);self.input(0x4000);self.call('test_step')
        self.assertEqual(self.bitmaps(),{})
        self.assertNotIn('src=canvas',self.log_text(True))

    def test_jpeg_date_and_guard_failures_have_details(self):
        self.arm();self.assertEqual(self.call('test_playback_small'),0)
        self.assertEqual(self.call('test_jdetail'),0x1002)
        self.date_ok=True;self.put(0xb23f6a80,3)
        self.assertEqual(self.call('test_playback_small'),0)
        self.assertEqual(self.call('test_jdetail'),0x1001)

    def test_run5_early_notice_loss_reposts_once_then_lasts_full_duration(self):
        self.arm();self.call('test_bind_notices');self.press();self.call('test_step')
        self.call('test_notice_update');self.assertEqual(len(self.popups),1)
        self.time+=205;self.native_popup=False;self.call('test_notice_update')
        self.assertEqual(self.call('test_notice_pending'),3)
        self.time+=249;self.call('test_notice_update');self.assertEqual(len(self.popups),1)
        self.time+=1;self.call('test_notice_update');self.assertEqual(len(self.popups),2)
        self.time+=1499;self.call('test_notice_update');self.assertTrue(self.native_popup)
        self.time+=1;self.call('test_notice_update');self.assertFalse(self.native_popup)
        self.call('test_step');log=self.log_text(True)
        self.assertEqual(log.count('result=popup_shown'),2)
        line=next(line for line in log.splitlines() if 'result=popup_shown' in line and 'pdetail=1' in line)
        self.assertIn('id=1 src=gui',line)

    def test_early_notice_retry_never_replaces_foreign_panel(self):
        self.arm();self.call('test_bind_notices');self.press();self.call('test_step')
        self.call('test_notice_update');self.time+=200;self.popup_id=123
        self.call('test_notice_update');self.assertEqual(self.call('test_notice_pending'),0)
        self.assertEqual(self.popup_closes,0)
        self.native_popup=False;self.time+=1000;self.call('test_notice_update')
        self.assertEqual(len(self.popups),1)

    def test_zero_native_error_and_invalid_date_never_leave_jdetail_zero(self):
        self.arm();self.date_ok=True;self.reserve_ok=False;self.reserve_zero=True
        self.assertEqual(self.call('test_playback_small'),0)
        self.assertEqual(self.call('test_jdetail'),0x100e)
        self.date_year=1979
        self.assertEqual(self.call('test_playback_small'),0)
        self.assertEqual(self.call('test_jdetail'),0x1003)

    def test_early_notice_repost_is_cancelled_by_new_fn_snapshot(self):
        self.arm();self.call('test_bind_notices');self.press();self.call('test_step')
        self.call('test_notice_update');self.time+=200;self.native_popup=False
        self.call('test_notice_update');self.assertEqual(self.call('test_notice_pending'),3)
        self.put(0xb1824f0c,1);self.input(0);self.input(0x4000)
        self.assertEqual(self.call('test_notice_pending'),0)
        self.time+=300;self.call('test_notice_update');self.assertEqual(len(self.popups),1)

    def test_early_notice_loss_can_repost_only_once(self):
        self.arm();self.call('test_bind_notices');self.press();self.call('test_step')
        self.call('test_notice_update');self.time+=200;self.native_popup=False
        self.call('test_notice_update');self.time+=250;self.call('test_notice_update')
        self.time+=200;self.native_popup=False;self.call('test_notice_update')
        self.assertEqual(self.call('test_notice_pending'),0)
        self.time+=1000;self.call('test_notice_update');self.assertEqual(len(self.popups),2)

    def view_fixture(self,kind=0,route=0,width=720,height=480,source_w=720,source_h=480,source_rows=None):
        self.put(self.symbol('view_hook'),1)
        source_rows=source_rows or source_h
        self.put(0xb1824f0c,4);self.put(0xb1828174,1 if kind==2 else 4)
        self.put(0xb23f6a80,4 if kind==2 else 2)
        self.width,self.height=width,height
        self.u.mem_write(0xb1801000,struct.pack('<HH',width,height))
        output=1 if route==0 else 4
        self.put(0xb181d3a4,output);self.u.mem_write(0xb181da91,bytes([0 if route==0 else 2]))
        root=0xb1d697dc if route==0 else 0xb1d6ad3c;frame=root+0xf8
        self.put(frame,1)
        self.u.mem_write(frame+4,struct.pack('<7H',2,source_w,source_w,source_w,source_rows,source_w,source_h))
        self.u.mem_write(frame+0x12,struct.pack('<HH',0,0))
        uv=0x5012d400 if source_w==1024 else 0x50000000+source_w*source_h
        self.put(frame+0x18,0x50000000,uv)
        self.u.mem_write(frame+0x70,struct.pack('<4H',0,0,source_w,source_h))
        for page in range(0x500,0x504):self.put(0xb2b74000+4*page,(page<<20)^0x14422)
        self.u.mem_write(0x50000000,bytes([81])*(source_w*source_rows))
        self.u.mem_write(uv,bytes([90,240])*(source_w*source_rows//4))
        gui=self.alias if kind==0 else 0xce200000
        self.u.mem_write(gui,bytes(width*height*4))
        self.u.mem_write(gui,b'\x00\x00\xff\xff\x00\xff\x00\x80')
        self.auto_frames=[(route,frame)]
        return frame

    def start_view_request(self):
        self.input(0);self.input(0x4000)

    def finish_view_shot(self):
        self.input(0x204000);self.call('test_step')

    def test_live_viewport_is_frozen_inside_fn_before_af_confirmation(self):
        self.arm();frame=self.view_fixture();self.start_view_request()
        self.assertEqual(self.call('test_view_valid'),1)
        self.assertEqual(self.bitmaps(),{})  # no file I/O without AF-ON
        self.u.mem_write(0x50000000,bytes(720*480));self.time+=50
        self.call('test_view',0,frame)  # request consumed: no second conversion
        self.finish_view_shot()
        with Image.open(BytesIO(next(iter(self.bitmaps().values())))) as image:
            self.assertEqual(image.convert('RGBA').getpixel((0,0)),(0,0,255,255))
            self.assertEqual(image.convert('RGBA').getpixel((1,0)),(127,128,0,255))
            self.assertEqual(image.convert('RGBA').getpixel((2,0)),(255,0,0,255))
        self.assertEqual(len(self.allocations),1);self.assertIn('vp=1',self.log_text())

    def test_run7_exact_1024x682_pitch_scales_to_720x480_and_reports_vms(self):
        self.arm();self.view_fixture(source_w=1024,source_h=682,source_rows=704)
        self.pixel_time=379;self.start_view_request();self.finish_view_shot()
        with Image.open(BytesIO(next(iter(self.bitmaps().values())))) as image:
            self.assertEqual(image.size,(720,480))
            self.assertEqual(image.convert('RGBA').getpixel((719,479)),(255,0,0,255))
        for field in ('vp=1','vw=1024 vh=682 vpitch=1024','vrows=704 vms=379'):
            self.assertIn(field,self.log_text())

    def test_run9_first_then_three_afc_readiness_changes_all_composite(self):
        self.arm()
        for n,confirm in enumerate((519,637,2109,953)):
            self.time+=6000
            self.view_fixture(source_w=1024,source_h=682,source_rows=704)
            self.pixel_guard=0 if n==0 else 12;self.pixel_time=379
            self.put(0xb23f7edc,0);self.put(0xb18698f4,0)
            self.u.mem_write(0xb23f6a81,b'\x00')
            started=self.time;self.start_view_request()
            self.assertEqual(self.call('test_view_valid'),1)
            self.assertEqual(len(self.bitmaps()),n)
            self.time=max(self.time,started+confirm);self.put(0xb23f6a80,2);self.u.mem_write(0xb23f6a81,b'\x00')
            self.finish_view_shot();self.input(0)
        log=self.log_text();self.assertEqual(log.count('vp=1 '),4)
        self.assertEqual(log.count('vguard=12 vstop=0 vretry=0'),3)
        self.assertEqual(log.count('vms=379'),4);self.assertEqual(len(self.bitmaps()),4)

    def test_playback_is_explicit_gui_only_with_no_live_frame_reuse(self):
        self.arm();frame=self.view_fixture(kind=2,source_w=1024,source_h=682)
        self.start_view_request();self.call('test_view',0,frame)
        self.assertEqual(self.call('test_view_valid'),0)
        self.put(0xb1828174,4);self.put(0xb23f6a80,2);self.finish_view_shot()
        self.assertIn('vp=0 vwhy=1',self.log_text());self.assertIn('kind=2',self.log_text())
        self.assertIn('vframe=0',self.log_text())

    def test_viewport_never_converts_while_idle_and_only_once_per_fn(self):
        self.arm();frame=self.view_fixture()
        for n in range(5):self.time+=1000;self.call('test_view',0,frame)
        self.assertEqual(self.call('test_view_valid'),0)
        self.start_view_request();self.assertEqual(self.call('test_view_valid'),1)
        self.u.mem_write(frame+4,b'\x07\x00');self.time+=1000
        self.call('test_view',0,frame)
        self.assertEqual(self.call('test_view_reason'),1)
        self.finish_view_shot();self.assertIn('vp=1',self.log_text())

    def test_missing_frame_wait_is_bounded_at_fn_then_saves_gui(self):
        self.arm();self.view_fixture();self.auto_frames=[];start=self.time
        self.start_view_request();self.assertLessEqual(self.time-start,302)
        self.assertEqual(self.word(self.symbol('view_request_id')),0)
        self.finish_view_shot()
        self.assertEqual(len(self.bitmaps()),1);self.assertIn('vp=7',self.log_text())

    def test_acquisition_timeout_never_cancels_an_inflight_conversion(self):
        self.arm();self.view_fixture();self.auto_frames=[];self.start_view_request()
        self.put(self.symbol('view_request_id'),self.word(self.symbol('attempt_count')))
        self.put(self.symbol('view_lock'),1);self.time+=1000
        self.assertEqual(self.call('test_view_waiting'),1)
        self.assertNotEqual(self.word(self.symbol('view_request_id')),0)
        self.put(self.symbol('view_lock'),0)
        self.assertEqual(self.call('test_view_waiting'),0)
        self.assertEqual(self.word(self.symbol('view_request_id')),0)

    def test_true_capture_guards_abort_and_log_exact_bits_with_elapsed_time(self):
        self.arm()
        for bit in (1,2,16,32):
            self.time+=6000;self.view_fixture();self.pixel_guard=bit;self.pixel_time=25
            self.start_view_request();self.assertEqual(self.call('test_view_reason'),8)
            self.put(0xb25519b8,0);self.put(0xb18698e8,0);self.put(self.symbol('test_capture_owned'),0)
            self.u.mem_write(0xb1869364,b'\x00');self.finish_view_shot();self.input(0)
            self.assertIn(f'vguard={bit} vstop=2',self.log_text())
        self.assertEqual(self.log_text().count('vms=25'),4)

    def test_non_af_busy_readiness_still_aborts(self):
        self.arm();self.view_fixture();self.pixel_guard=8;self.pixel_af=False
        self.start_view_request();self.assertEqual(self.call('test_view_reason'),8)
        self.u.mem_write(0xb23f6a81,b'\x00');self.finish_view_shot()
        self.assertIn('vguard=8 vstop=2',self.log_text())

    def test_changed_frame_retries_once_with_next_owned_frame(self):
        self.arm();frame=self.view_fixture();self.mutate_frame=frame;self.mutate_count=1
        self.auto_frames=[(0,frame),(0,frame)];self.pixel_time=379
        self.start_view_request();self.assertEqual(self.call('test_view_valid'),1)
        self.assertEqual(self.forwarded_frames,2);self.finish_view_shot()
        self.assertIn('vretry=1',self.log_text());self.assertIn('vp=1',self.log_text())
        self.assertIn('vms=758',self.log_text());self.assertEqual(len(self.allocations),1)

    def test_repeated_frame_changes_stop_after_one_retry(self):
        self.arm();frame=self.view_fixture();self.mutate_frame=frame;self.mutate_count=3
        self.auto_frames=[(0,frame)]*3;self.pixel_time=379
        self.start_view_request();self.assertEqual(self.forwarded_frames,2)
        self.assertEqual(self.call('test_view_valid'),0);self.finish_view_shot()
        self.assertIn('vp=6',self.log_text());self.assertIn('vretry=1',self.log_text())

    def test_viewport_bad_format_and_mapping_fall_back_without_pixel_access(self):
        self.arm();frame=self.view_fixture();self.u.mem_write(frame+4,b'\x07\x00')
        self.start_view_request();self.assertEqual(self.call('test_view_reason'),3);self.finish_view_shot()
        self.assertIn('vp=3',self.log_text())
        self.time+=6000;self.input(0);self.u.mem_write(frame+4,b'\x02\x00')
        self.auto_frames=[(0,frame)];self.put(0xb2b74000+4*0x500,0);self.input(0x4000)
        self.finish_view_shot();self.assertIn('vp=5',self.log_text())

    def test_cancelled_fn_discards_already_frozen_background(self):
        self.arm();frame=self.view_fixture();self.start_view_request();self.input(0)
        self.call('test_view',0,frame);self.call('test_step')
        self.assertEqual(self.bitmaps(),{});self.assertIn('fn_released',self.log_text())

    def test_viewport_evf_input_downscales_under_gui_without_second_allocation(self):
        self.arm();self.view_fixture(route=2,width=1024,height=768,source_w=1024,source_h=682)
        self.start_view_request();self.finish_view_shot()
        with Image.open(BytesIO(next(iter(self.bitmaps().values())))) as image:
            self.assertEqual(image.size,(720,480))
        self.assertEqual(len(self.allocations),1);self.assertIn('output=4',self.log_text())

    def test_viewport_no_marker_observer_does_not_read_frame_or_allocate(self):
        self.call('test_view',0,1)
        self.assertEqual(self.call('test_view_valid'),0);self.assertEqual(self.allocations,[])
        self.assertEqual(self.fs_calls,[])

    def test_real_shared_consumer_bridge_copies_once_before_native_forward(self):
        self.arm();self.view_fixture();self.erase_on_forward=True;self.start_view_request()
        self.assertEqual(self.forwarded_frames,1);self.assertEqual(self.call('test_view_valid'),1)
        self.finish_view_shot()
        with Image.open(BytesIO(next(iter(self.bitmaps().values())))) as image:
            self.assertEqual(image.convert('RGBA').getpixel((100,100)),(255,0,0,255))

    def test_run6_playback_release_then_confirmed_save_is_upright(self):
        self.arm();self.put(0xb1824f0c,4);self.put(0xb1828174,1);self.put(0xb23f6a80,4)
        self.menu_fixture();self.time=9833
        self.input(0);self.input(0x4000);self.time+=160;self.input(0)
        self.put(0xb23f6a80,2);self.call('test_step')
        self.assertEqual(self.bitmaps(),{});self.assertIn('result=fn_released',self.log_text())
        self.time=11309;self.put(0xb23f6a80,4)
        self.input(0x4000);self.time+=79;self.input(0x204000)
        self.put(0xb1828174,4);self.put(0xb23f6a80,2);self.call('test_step')
        self.assertEqual(len(self.bitmaps()),1)
        with Image.open(BytesIO(next(iter(self.bitmaps().values())))) as image:
            self.assertEqual(image.convert('RGBA').getpixel((0,0)),(255,0,0,255))
            self.assertEqual(image.convert('RGBA').getpixel((0,479)),(0,0,255,255))
        self.assertIn('kind=2',self.log_text());self.assertIn('confirm_ms=79',self.log_text())

    def test_log_rollover_and_menu_registry_geometry_refusal(self):
        self.arm();self.input(0);self.input(0x4000);self.input(0);self.call('test_step')
        first=self.log_text();self.put(self.symbol('log_size'),65536)
        path=next(name for name in self.files if name.endswith('.LOG'))
        self.files[path].extend(bytes(65536-len(self.files[path])))
        self.put(0xb1824f0c,1);self.u.mem_write(0x1620a900+7*24+10,struct.pack('<H',721))
        self.input(0x4000);self.call('test_step')
        self.assertEqual(self.bitmaps(),{})
        self.assertIn('result=surface_refused',self.log_text())
        self.assertIn('detail=5',self.log_text())
        self.assertEqual(sum(name.endswith('.LOG') for name in self.files),2)
        self.assertTrue(bytes(self.files[path]).decode('ascii').startswith(first))


if __name__=='__main__':
    unittest.main()
