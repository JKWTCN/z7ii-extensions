# SPDX-License-Identifier: MIT
"""Replay photo and movie AF menus with Unicorn 2 and a local C 1.70 image.

Run python -B extensions/tests/focus_modes.py Z7_2_0170.bin with the module
build tools on PATH. No camera, recognition hardware or SD writes are used.
"""
from pathlib import Path
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_THUMB
from unicorn.arm_const import (UC_CPU_ARM_CORTEX_A15, UC_ARM_REG_LR, UC_ARM_REG_PC,
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_SP)

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from extensions import build_modules
from tools.build import BASE, extract_master

MODULE, STOP, BUFFER = 0x20000000, 0x30010000, 0x30011000
SELECTOR, DISPLAY_STATE = 0xb25519b8, 0xb202c016
PROPS = [(0x56b, 0x56c, 0x58a, 0x58b), (0xc29, 0xc2a, 0xc3b, 0xc3c)]
FEATURES = ['subject_tracking', 'custom_wide_af', 'bird_af', 'aircraft_af', 'vehicle_af', 'usb_af']


def replay(firmware):
    packed, info = build_modules.build()
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A15)
    for start, size in [(BASE, (len(firmware)+4095) & ~4095), (MODULE, 12 << 20),
                        (0xafc3d000, 0x19000), (0xb1800000, 32 << 20), (0x30000000, 0x20000)]:
        cpu.mem_map(start, size)
    cpu.mem_write(BASE, firmware)
    for offset in (0xc018, 0xc024):
        src, dst, size = struct.unpack_from('<III', firmware, offset)
        if offset == 0xc024:
            size = 0x20000  # Include the following shooting and i-menu descriptors.
        cpu.mem_write(dst, firmware[src-BASE:src-BASE+size])

    def read(address, size=4):
        return int.from_bytes(cpu.mem_read(address, size), 'little')

    def write(address, value, size=4):
        cpu.mem_write(address, value.to_bytes(size, 'little'))

    def symbol(name):
        return MODULE + info['symbols'][name]

    def call(entry, *args):
        address = symbol(entry) if isinstance(entry, str) else entry
        cpu.reg_write(UC_ARM_REG_SP, STOP - 16)
        cpu.reg_write(UC_ARM_REG_LR, STOP + 1)
        for i, arg in enumerate(args):
            if i < 4:
                cpu.reg_write(UC_ARM_REG_R0+i, arg)
            else:
                write(STOP-16+(i-4)*4, arg)
        try:
            cpu.emu_start(address | 1, STOP, count=500000)
            assert cpu.reg_read(UC_ARM_REG_PC) == STOP
        except Exception:
            print(f'{entry} at PC {cpu.reg_read(UC_ARM_REG_PC):#x}, LR {cpu.reg_read(UC_ARM_REG_LR):#x}')
            raise
        return cpu.reg_read(UC_ARM_REG_R0)

    def load_module():
        cpu.mem_write(MODULE, packed[64:64+info['image_bytes']])
        cpu.mem_write(MODULE+info['image_bytes'], bytes(info['bss_bytes']))
        for offset in info['relocations']:
            write(MODULE + offset, MODULE + read(MODULE + offset))

    load_module()

    props = {0x56b: 2, 0xc29: 4}
    saved, card = {}, {}
    fail_save = False
    output = 1
    success = {symbol(name) & ~1 for name in ('z72_subject_af_start_task', 'bird_af_prepare',
                                               'z72_usb_af_prepare', 'z72_inline_call_install')}
    success.update(symbol(name) & ~1 for name in ('z72_live_frame_install', 'mf_phase_install',
                                                  'mf_rangefinder_install'))
    success.update((0x1052336a, 0x10633290, 0x10604b0c, 0x10542628, 0x10360f2e))

    beeps, cursors, texts = [], [], {}
    pressed = set()

    def service(cpu, address, size, _):
        arg = cpu.reg_read(UC_ARM_REG_R0)
        value = cpu.reg_read(UC_ARM_REG_R1)
        result = int(address in success)
        if address in (0x1063c7d4, 0x10360bce):
            result = props.get(arg, 0)
        elif address == 0x1063c7e0:
            props[arg] = value
        elif address == symbol('extension_settings_load_record') & ~1:
            if arg in card:
                write(value, card[arg])
                result = 1
        elif address == symbol('extension_settings_write_slot') & ~1:
            if not fail_save:
                saved[arg] = read(value)
                result = 1
        elif address == 0x1022cfa6:
            result = int(arg in pressed)
        elif address == 0x103a30f0:
            write(arg, 1000000, 8)
        elif address == 0x10636a06:
            texts[value] = bytes(cpu.mem_read(arg, 4)).split(b'\0')[0]
        elif address == 0x1063ac0c:
            cursors.append(value)
        elif address == 0x10228d3a:
            beeps.append(arg)
        elif address == 0x1062e59c:
            result = 1000
        elif address == 0x105c2a5c:
            write(0xb202ee24+0x14, value)
        elif address == 0x1058b8c6:
            write(0xb1823aac, arg)
        elif address == 0x105c0262:
            write(0xb1821964, arg, 1)
        elif address == 0x10521880:
            result = 0xb3004000
        elif address == 0x10631946:
            result = output
        elif address in (0x10360fac, 0x10360f44):
            cpu.mem_write(arg, bytes(cpu.mem_read(value, cpu.reg_read(UC_ARM_REG_R2))))
            result = arg
        cpu.reg_write(UC_ARM_REG_R0, result)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    # Leave the native AF setters, row lookups and cursor logic in the replay.
    services = [0x10580590, 0x103a30f0, 0x1063ab74, 0x10636a06, 0x1063464e, 0x10634622, 0x1063bf76, 0x10638982, 0x1063ac0c,
                0x1063c7d4, 0x1063c7e0, 0x10360bce, 0x10360fac, 0x10360f44,
                symbol('extension_settings_write_slot') & ~1, 0x10554cf8, 0x10553eec, 0x106332fe,
                0x106355a0, 0x1061dcbe, 0x1062e59c, 0x104e6402, 0x10631946, 0x10632494,
                0x1060cfa4, 0x106230f6, 0x106230fc, 0x1060d03e, 0x10604782, 0x10604962,
                0x106119fa, 0x1061006a, 0x10612d08, 0x106127cc, 0x10612b8a, 0x106101c0,
                0x1060dcbe, 0x1060e05e, 0x105c2054, 0x104a96fe, 0x1029c950, 0x10271de4,
                0x1022cfa6, 0x105c0244, 0x106b91a0, 0x1053ca5c, 0x105c07a2, 0x105c72dc,
                0x105c2a00, 0x105c73d2, 0x105c2a5c, 0x1058b8c6, 0x105c2c36, 0x1058be98,
                0x1058b30a, 0x105c1eb0, 0x105c2ad0, 0x10613c72, 0x105c111c, 0x10657a4c,
                0x105c10d4, 0x105c10c6, 0x10633f8c, 0x105c0262, 0x1063c870, 0x1063c852,
                0x10521880, 0x1060d026, 0x1052833c, 0x105c0d68, 0x105c0a18, 0x10360f12, 0x10634176, 0x1057f73e, 0x10228d3a]
    services.extend(symbol(name) & ~1 for name in ('extension_settings_load_record',
                                                    'extension_settings_module_drive'))
    for address in success.union(services):
        cpu.hook_add(UC_HOOK_CODE, service, None, address, address)

    def switch(bank):
        write(SELECTOR, bank)
        props[0x168c] = bank
        write(DISPLAY_STATE, 0, 2)

    def update():
        for name in FEATURES:
            call(read(symbol('z72_'+name)+52))  # z72_feature.update_live

    def selected():
        return call('z72_photo_af_selected_target')

    def select(bank, target):
        return call('z72_photo_af_select', bank, target)

    write(0xb1866d88, 0x106d103d)  # Runtime AF callback
    write(0xb25d874c, 0x104be877)  # Stock live display subscriber
    write(0xb202f728, 0xb1821b1c)
    write(0xb181d3a4, 1)
    write(0xb181da91, 0, 1)
    switch(0)
    for i, name in enumerate(FEATURES):
        feature = symbol('z72_'+name)
        resources = read(feature+76)
        call(read(resources+16), 0x900+i*16, 0xd00+i*16)
        if i >= 2:
            assert call(read(feature))  # Register the custom-wide providers.
    assert call('z72_user_settings_load')  # Validate all profiles, including movie C1/C2
    assert call('z72_photo_af_prepare')
    assert call('z72_i_menu_prepare')
    call('z72_photo_af_publish')
    assert call('z72_photo_af_count') == 21
    ids = [call('z72_photo_af_target', i) for i in range(10, 21)]
    assert sorted(ids) == list(range(11, 22))
    for bank, (page, stock) in enumerate([(0xb2bb8eec, 10), (0xb2bba8b4, 8)]):
        switch(bank)
        focus, area, wide, auto = PROPS[bank]
        for mode in (0, 1, 2, 4):
            props[focus] = mode
            expected = [] if not mode or mode == 4 and not bank else [
                i for i in ids if mode != 1 or i != 13]
            count = call('z72_photo_af_available_targets', BUFFER)
            assert [read(BUFFER+i*4) for i in range(count)] == expected
            for target in set(ids) - set(expected):
                assert not select(bank, target)
            # f2 cycling stays in photo mode and respects the native focus restrictions.
            count = call('z72_photo_af_cycle_targets', BUFFER)
            native = [i for i in range(1, 11) if i != (3 if mode == 1 else 1)]
            cycle = native + expected if not bank and mode in (1, 2) else []
            assert [read(BUFFER+i*4) for i in range(count)] == cycle
        if bank:
            assert not select(bank, 1) and not select(bank, 3)  # Pinpoint and Dynamic-area AF
        props[focus] = 4 if bank else 2
        other = [props.get(k) for k in PROPS[1-bank]]
        header = read(page+40)
        assert read(header+20) == 0x80000 + stock + len(ids)
        rows, maps = read(header+12), read(header+16)
        for index, target in enumerate(ids, stock):
            row = rows + 28*index
            assert read(row+24) == 0x3500 + target
            events = read(maps + index*4)
            action = read(events+6*16+4)
            assert action == read(events+11*16+4)  # OK and touch
            assert call(action, 0, 0, 0, 0) == 0
            assert selected() == target
            assert call('z72_photo_af_sync_icon') == read(row+20) != 0
            assert props[area] == (4 if target in (11, 12, 14, 18, 19, 20) else 6)
            if target >= 14:
                assert props[wide if props[area] == 4 else auto] == 1
                assert call('z72_subject_af_custom_mode')
            assert [props.get(k) for k in PROPS[1-bank]] == other
        assert select(bank, 2) and not selected()
    print('PASS both shooting menus, OK/touch, AF-S, AF-C, movie AF-F and MF filtering')

    def profile(name, index=0):
        return read(symbol('z72_'+name)+192) + 32*index

    def restore(name, value, index=0):
        record = profile(name, index)
        assert call(read(read(record)+16), value)
        write(BUFFER, value)
        assert call(read(record+20), BUFFER, 1)

    # Exercise the transition where the GUI mode changes before property 168c.
    switch(0)
    assert select(0, 14)
    write(SELECTOR, 1)
    before = props.copy()
    assert not call('z72_subject_af_custom_mode') and not selected()
    assert not select(1, 15) and not select(0, 15)
    update()
    assert props == before
    switch(1)
    assert not select(1, 1) and not select(1, 3)  # Photo Pinpoint and Dynamic
    assert select(1, 15)
    bird = read(profile('bird_af'))
    assert saved[bird] == 4 | (6 << 16)
    for state in (0, 0x100, 0x200, 0x300, 0x400, 1):
        write(DISPLAY_STATE, state, 2)
        assert bool(call('z72_subject_af_custom_mode')) == (state in (0, 0x100, 0x200, 0x300))
    write(DISPLAY_STATE, 0x100, 2)
    for blocked in (0xb1824f0c, 0xb1828174):
        write(blocked, 1, 1)
        assert not call('z72_subject_af_custom_mode')
        write(blocked, 0, 1)
    fail_save = True
    before = props.copy()
    assert not select(1, 14) and selected() == 15 and props == before
    fail_save = False
    restore('bird_af', saved[bird])
    for bank in (1, 0, 1):
        switch(bank)
        assert not call('z72_subject_af_custom_mode')
        update()
        assert selected() == 14+bank and call('z72_subject_af_custom_mode')
    restore('bird_af', 4)  # Legacy photo-only file
    update()
    assert not selected()
    switch(0)
    update()
    assert selected() == 14
    assert select(0, 11)
    assert call('wide_af_live_scale') == 0x1414
    switch(1)
    assert not call('wide_af_live_scale')
    update()
    assert select(1, 12)
    assert saved[read(profile('custom_wide_af', 1))] == 2
    for bank in (0, 1):
        switch(bank)
        update()
        assert selected() == 11+bank
        assert call('z72_face_area', call('z72_face_focus'), 1+bank) == 4
        assert select(bank, 13)
        update()
        assert call('subject_tracking_live_session')
        key = read(symbol('z72_subject_tracking')+112)
        assert call(key, 0x1b, BUFFER) == 1-bank  # Native movie OK latches
    assert saved[read(profile('subject_tracking'))] == 3
    assert not call(key, 0x19, BUFFER) and not selected()
    switch(0)
    update()
    assert selected() == 13
    assert select(0, 2)
    print('PASS selector changes, recording states, rollback, restore, C1/C2 and tracking')

    values, cursor, state, setting = 0xb20327b4, 0xb1824570, 0xb1821964, 0xb1824270
    for bank, scene, stock in [(0, 0x47, 9), (0, 0x48, 9), (1, 0x70, 8)]:
        switch(bank)
        props[PROPS[bank][0]] = {0x47: 1, 0x48: 2, 0x70: 4}[scene]
        assert select(bank, 21)
        write(state, 0x3100 if bank else 0, 2)
        write(0xb1824568 + 4*bank, 2)
        write(values, 1+bank, 1)
        tile = 0xb2032c6c + 2*2
        write(tile, 1, 2)
        assert not call('z72_af_i_handles', 0x1b)
        write(tile, 0xb if bank else 0x15, 2)
        assert call('z72_af_i_handles', 0x1b)
        assert call('z72_af_i_handles', 0x41)
        expected = stock + len(ids) - (scene == 0x47)
        for output in (1, 4):
            write(state, 0x3100 if bank else 0, 2)
            write(state+4, BUFFER)
            write(values, 1+bank, 1)
            write(values+0x194+2*8+4, 0)
            call('af_i_root_ok')
            assert read(state, 2) == {0x47: 0x1601, 0x48: 0x1701, 0x70: 0x3f01}[scene]
            assert call('z72_af_i_open') and read(values+2, 2) == expected
            grid = read(setting+0x70)
            assert read(grid) == (0x1c00 | scene) and read(grid+8) == expected+2
            assert read(cursor) == expected-1  # USB Auto
            call(0x1060263a, stock)
            call('af_i_confirm')
            assert selected() == (11 if scene == 0x47 else 13)
            call(0x1060263a, stock-1)
            call('af_i_confirm')
            assert not selected()
            assert props[PROPS[bank][1]] == 6 and props[PROPS[bank][3]] == 2
            assert select(bank, 21)
        assert select(bank, 2)
    print('PASS AF tile routing, LCD and EVF grids, native and extension selection')

    # Build the wheel with Nikon’s movie option filters and use both dials.
    for option in (0x110a, 0x110b, 0x11bb, 0x11bc, 0x110c, 0x11bd, 0x11be):
        props[option] = 1
    write(state, 0x3100, 2)
    write(values, 2, 1)
    assert select(1, 10)
    call('af_i_wheel_42')
    assert read(symbol('af_i_wheel_stock')) == 8 and read(symbol('af_i_wheel_count')) == 19
    assert selected() == 13
    call('af_i_wheel_44')
    assert not selected() and props[0xc2a] == 6 and props[0xc3c] == 2

    # The native dial task populates the last word for enabled movie rows.
    write(0xb1811ee9, 12, 1)
    # Include stale photo Pinpoint and Dynamic flags during a switch.
    for row in (0, 1, *range(6, 14)):
        write(0xb1816c9c+16*row+12, 1)
    assert select(1, 10)
    for target in ids + [0]:
        call('af_dial_dispatch', 0, 1)
        call('z72_photo_af_dial_update')
        assert selected() == target
    assert props[0xc2a] == 1
    call('af_dial_dispatch', 0, 1)
    call('z72_photo_af_dial_update')
    assert props[0xc2a] == 3
    call('af_dial_dispatch', 0, -1)
    switch(0)
    before = props.copy()
    call('z72_photo_af_dial_update')
    assert not selected() and props == before
    print('PASS movie wheel, area dial, wrapping and discarding stale input')

    # A custom-size C1 and a native area use the same geometry tables. Switch
    # before the next GUI pass, then verify both the shape and subject return.
    live, original = 0xb23cda64, 0x118da694
    write(0xb1866d68, 1)
    write(0xb1866db0, original)
    write(0xb1866db8, 0x118db2ac)
    cpu.mem_write(live, bytes(cpu.mem_read(original+36*28, 9*28)))
    assert call('wide_save_preset', 0, 0x0f13, 3)
    assert select(0, 11) and call('z72_subject_af_custom_mode')
    assert read(live+8, 2) < 2244 and read(live+10, 2) < 1503
    switch(1)
    assert select(1, 2) and read(live+8, 2) == 2244 and read(live+10, 2) == 1503
    switch(0)
    update()
    assert selected() == 11 and call('wide_af_live_scale') == 0x0f13
    assert call('z72_subject_af_custom_mode')
    switch(1)
    update()
    assert select(1, 11) and call('wide_af_live_scale') == 0x0f13
    assert call('z72_subject_af_custom_mode') and read(live+8, 2) < 2244
    assert select(1, 2) and read(live+8, 2) == 2244
    switch(0)
    update()
    assert selected() == 11 and select(0, 2)
    print('PASS C1 geometry, custom detection and native area restoration')

    # Submit a synthetic native recognition job to the installed association
    # callback. The old frame must expire even with matching AF settings.
    job, frame, desc = 0xb3000000, 0xb3001000, 0xb3002000
    image, pixels = 0xafc3dc00, 0xb3100000
    for address, value in [(job+12, desc), (desc+4, 0x203), (job+0x1c, 0x21),
                           (job+0x180, frame), (0xb25ef020, frame), (frame+0x14c, 4),
                           (frame+0x7c, desc), (desc+0x44, image), (job+0xdc, image)]:
        write(address, value)
    write(job+0x178, 6, 1)
    write(job+0xac, 384, 2)
    write(job+0xba, 384, 2)
    write(job+0xbc, 256, 2)
    write(image, 0x01020304)
    detector = read(symbol('z72_usb_af')+108)
    for bank, focus in ((0, 2), (1, 2), (1, 4)):
        switch(bank)
        props[PROPS[bank][0]] = focus
        assert select(bank, 21)
        write(DISPLAY_STATE, 0x200 if bank else 0, 2)
        write(job+0x1c4, 1)
        write(job+0xac, 0, 2)  # An incompatible stride leaves the native job alone.
        call(read(0xb186bdc4), job)
        assert read(job+0x1c4) == 1
        write(job+0xac, 384, 2)
        call(read(0xb186bdc4), job)
        assert not read(job+0x1c4)
        assert call('z72_subject_af_take_frame', detector, pixels, BUFFER, BUFFER+64, 100)
        assert read(pixels) == read(image) and read(BUFFER+8) == focus
        assert call('z72_subject_af_frame_current', BUFFER, BUFFER+64)
        switch(1-bank)
        assert not call('z72_subject_af_frame_current', BUFFER, BUFFER+64)
    print('PASS photo and recording AF job delivery and stale-frame rejection')

    # Exercise the confirmation overlay, with the native palette and beep
    # queue mocked. The AF-C extension must remain silent in movies.
    write(0xb1800008, 0)
    call(read(symbol('z72_afc_feedback')+52))
    owner = 0xb3140000
    write(0xb1862dc4, owner)
    write(0xb23f7edc, 1)
    write(owner+0xeaa8, 1)
    for bank, focus in ((0, 2), (1, 2), (1, 4)):
        switch(bank)
        write(owner+12, focus)
        write(0xb23f7edc+0x25, focus, 1)
        write(0xb181a545, focus, 1)
        write(BUFFER+10, 0x101, 2)
        call('confirm_focus', owner, 1)
        call('focus_overlay', BUFFER)
        assert read(BUFFER+10, 1) == 2
        assert len(beeps) == 1  # Photo confirmation only
        switch(1-bank)
        write(BUFFER+10, 0x101, 2)
        call('focus_overlay', BUFFER)
        assert read(BUFFER+10, 1) == 1

    write(0xb180854c, 0, 1)
    for bank in (0, 1):
        switch(bank)
        write(DISPLAY_STATE, 0x300 if bank else 0, 2)
        call('mf_before_live')
        call('mf_after_live')
        assert call('mf_session')
        switch(1-bank)
        assert not call('mf_session')
    print('PASS focus confirmation, movie beep suppression and manual focus sessions')

    # Bind the two shooting roots in startup order. Use the real profile save
    # and apply callbacks, stubbing only card writes and native widget calls.
    for slot in (267, 268):
        write(0xb20287b8 + 12*slot, BUFFER+128)
    write(BUFFER, 0, 8)
    assert call('z72_movie_menu_prepare', BUFFER)
    assert call('z72_photo_menu_prepare', symbol('z72_setup_menu_open'), BUFFER)
    call('z72_setup_menu_publish_choice', read(BUFFER), read(BUFFER+4))
    call('z72_movie_menu_publish')
    call('z72_photo_menu_publish')

    rotation = 0xb2bb720c
    roots = (0xb18556dc, 0xb1852724)
    label = 0x9e5
    labels = {}
    for index, name in enumerate(build_modules.FEATURES):
        labels[name] = label
        label += call('z72_feature_label_count', index)

    def rows(header):
        table = read(header+12)
        return {read(table+28*i): i for i in range(read(header+20, 2))}

    def action(header, index, event):
        events = read(read(header+16)+4*index)
        for offset in range(0, 107*16, 16):
            code = read(events+offset)
            if code == event:
                return read(events+offset+4)
            if code == 0x31a:
                break
        raise AssertionError((hex(header), index, hex(event)))

    photo, movie = map(rows, roots)
    linked = ('people_af', 'pet_af', 'custom_wide_af', 'subject_boxes',
              'subject_shield', 'tracking_reacquire', 'non_cpu_focus')
    assert set(photo) & set(movie) & set(labels.values()) == {labels['z72_'+n] for n in linked}

    def open_page(bank, name, event=0x257):
        header = roots[bank]
        index = (photo, movie)[bank][labels['z72_'+name]]
        callback = action(header, index, event)
        assert callback == action(header, index, 0x27d) != 0
        assert not call(callback, 0, 0, 0, 0)
        return read(rotation+40)

    def status(bank, name):
        index = (photo, movie)[bank][labels['z72_'+name]]
        return read(read(roots[bank]+12)+28*index+20)

    for name in linked:
        assert open_page(0, name) == open_page(1, name, 0x27d)
    for name in ('subject_shield', 'tracking_reacquire', 'subject_boxes'):
        for bank in (1, 0):
            child = open_page(bank, name)
            assert not call(action(child, 1-bank, 0x257), 0, 0, 0, 0)
            assert status(0, name) == status(1, name) == 0xd1+bank
    print('PASS seven focus pages in both shooting menus and shared controls')

    def choose(bank, name, old, new, event=0x257):
        switch(1-bank)  # Opening a menu must target that menu even with the selector opposite.
        child = open_page(bank, name, event)
        call(read(read(rotation+16)), rotation)
        assert cursors[-1] == (0x3650 if name == 'people_af' else 0x3652) + old
        return call(action(child, new, event), 0, 0, 0, 0)

    def check_detection(faces, pets):
        for bank in (0, 1):
            switch(bank)
            assert bool(call('people_af_enabled_epoch')) == faces[bank]
            assert call('pet_af_mode') == pets[bank]
            assert status(bank, 'people_af') == 0xd1+faces[bank]
            assert status(bank, 'pet_af') == 268-bank
            assert texts[268-bank] == (b'OFF', b'Cat', b'Dog')[pets[bank]]
        write(SELECTOR, 0)  # The switch is still in progress.
        assert not call('people_af_enabled_epoch') and not call('pet_af_enabled_epoch')

    check_detection((1, 0), (0, 0))
    assert not choose(0, 'pet_af', 0, 1)
    assert not choose(1, 'pet_af', 0, 2, 0x27d)
    assert not choose(1, 'people_af', 1, 0, 0x27d)
    assert not choose(0, 'people_af', 0, 1)
    check_detection((0, 1), (1, 2))
    for name, values in [('people_af', (0, 1)), ('pet_af', (1, 2))]:
        for bank, value in enumerate(values):
            file = read(profile(name, bank))
            assert saved[file] == value
            card[file] = value
    fail_save = True
    assert choose(1, 'pet_af', 2, 0) and choose(1, 'people_af', 0, 1)
    check_detection((0, 1), (1, 2))
    fail_save = False
    assert not choose(1, 'pet_af', 2, 0)
    assert not choose(1, 'people_af', 0, 1)
    assert not choose(0, 'people_af', 1, 0)
    check_detection((1, 0), (1, 0))
    print('PASS independent face and animal profiles, menu cursors, switching and failed writes')

    # Present an eligible native face to the occlusion guard. timed_focus
    # stays zero if this focus mode should leave phase selection to Nikon.
    work, table, state = 0xb21ade80, 0xb3141000, 0xb3142000
    meas = work+0xfb90
    for address, value in [(work+0x14, 4), (work+0x84, 1), (0xb1862dc4, work),
                           (0xb18636b8, work+4), (meas+0x64, 1), (meas+0xa4, 0xb21d8bdc),
                           (0xb1863684, state), (work+0x8c, 1), (work+0x98, 0x1000100),
                           (work+0x9c, 0x800080), (meas+0xa8, 0x1000100), (meas+0xac, 0x10001)]:
        write(address, value)
    write(table+4, 1, 2)
    write(state+0x3c, 4, 1)
    write(state+9, 1, 1)
    switch(1)
    props[0xc2a], props[0xc3c] = 6, 1
    for mode, released, held in [(0, 0, 0), (1, 0, 1), (2, 0, 2), (4, 2, 0)]:
        props[0xc29] = mode
        for half_press, expected in enumerate((released, held)):
            pressed = {0x58} if half_press else set()
            write(BUFFER, 0)
            call('meter_select', table, 1, 1, BUFFER, BUFFER+32)
            assert read(BUFFER) == expected, (mode, half_press, read(BUFFER))
    pressed.clear()
    print('PASS movie occlusion guard respects AF-S, AF-C, AF-F half-press lock and MF')

    # Reload from a card with all four files, then one with only the two
    # legacy files. The settings loader must keep the existing photo values.
    for name, stems in [('people_af', (b'PEOPLEAF', b'PEOPMOV')), ('pet_af', (b'PETMODE', b'PETMOV'))]:
        for bank, stem in enumerate(stems):
            assert bytes(cpu.mem_read(read(profile(name, bank))+1, 8)).rstrip(b'\0') == stem

    for legacy in (False, True):
        if legacy:
            for name in ('people_af', 'pet_af'):
                del card[read(profile(name, 1))]
        load_module()
        assert call('z72_user_settings_load')
        for bank in (0, 1):
            switch(bank)
            assert bool(call('people_af_enabled_epoch')) == (bank and not legacy)
            assert call('pet_af_mode') == (1 if not bank else 0 if legacy else 2)
    print('PASS restoration of separate detector settings and legacy photo-only files')


if __name__ == '__main__':
    replay(extract_master(Path(sys.argv[1]).read_bytes()))
