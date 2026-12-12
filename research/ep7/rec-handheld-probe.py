#!/usr/bin/env python3
"""Replay the Rec, take, RAW record and file-service seams."""

import argparse
import json
from pathlib import Path
from runpy import run_path
from struct import pack, unpack


hdr = run_path(str(Path(__file__).with_name('rec-hdr-probe.py')))
Replay, require = hdr['Replay'], hdr['require']
SP, SHOOTER, SEQUENCE = hdr['SP'], hdr['SHOOTER'], hdr['SEQUENCE']
FRAME_TABLE, CANCEL_TABLE = 0x6223D178, 0xA26A0804
CAP, JOB, NEXT_JOB = 0x19400000, 0x19408000, 0x19409000
REQUEST, NODE = 0x1940C000, 0xA2787078
RAW_BASE, RAW_BYTES = 0xB0000000, 0x1EFA000
PATH = b'C:\\DCIM\\100OLYMP\\PC060010.ORF\0'
FRAME_IDS = (3, 8, 20, 25)
RECORD_KIND = 1
EXPOSURE_PACKET, CACHED_FLAG = 0x19410100, 0x19410200


class HandheldReplay(Replay):
    flash_up = False

    def __init__(self, image, engine):
        super().__init__(image, engine)
        self.shells.update({0x602C1291: lambda: self.ret(0), 0x602C12F4: lambda: self.ret(0),
                            0x6016548D: lambda: self.ret(int(self.flash_up))})


def startup_zoom(m, requested, active):
    m.add('base_settings_root', 0x62253598, pack('<I', 0x62509E30))
    m.add('session_finish_flag', 0x62248502, bytes(1))
    m.set_property(33, 200 if active else 100)
    m.set_property(34, active)
    writes = []

    def base_write():
        writes.append((m.regs['d0'], m.regs['d1']))
        m.ret(0)

    del m.shells[0x602CBC5D]
    m.shells[0x602CC122] = base_write
    m.shells[0x602CC0FC] = lambda: m.ret(requested)

    def enter():
        m.replay(0x602B36CE, mid=True, stop=(0x602B36D3,))
        require(m.regs['sp'] == SP, 'settings session stack changed')
        return tuple(m.word(hdr['PROPERTIES'] + sid * 4) for sid in (34, 33))

    expected = [(34, 0), (33, 100)] if requested or active else []
    require(enter() == (0, 100) and writes == expected, 'teleconverter retained at boot')
    m.set_property(34, 1)
    m.set_property(33, 200)
    require(enter() == (1, 200) and writes == expected, 'second session reset manual telephoto')


def menu_label(m):
    # Replay both value columns and the separate help renderer. A 049 help
    # string overwrote the end of the 33-unit inline field.
    text_buffer = 0x19410000
    m.add('button_label_text', text_buffer, bytes(80))

    def fill_label():
        m.write(m.regs['a0'], bytes([m.regs['d0']]) * m.regs['d1'])
        m.ret(0)

    m.shells[0x4700115E] = fill_label
    options = hdr['REC_OPTIONS'][:-1] + (473, 3200)
    rows = []
    for sid, picker, items in ((47, 0x6119A88C, (0x611BF6EC, 0x611CCE58)),
                               (48, 0x6119A8BC, (0x611BF734, 0x611CCEA0))):
        require(m.word(picker + 8) == sid, 'picker belongs to a different button')
        count = m.native_value(0x602B9F70, sid)
        require(count == len(options) and tuple(m.native_value(0x602B9FDB, sid, index=i)
                for i in range(count)) == options, f'button {sid} lost a function')
        for item in items:
            require(m.word(item) == sid, 'wrong function value column')
            rows.append((m.word(item + 12), unpack('<H', m.read(item + 16, 2))[0], 'Handheld 20M'))
    rows.extend([(0x611D78CC, 43, 'Handheld 20M'), (0x611D7B9C, 43, 'Close flash. Press once for 20M.')])
    for table, count, label in rows:
        m.write(text_buffer, b'\xa5' * 80)
        m.word_set(SP + 4, text_buffer)
        m.replay(0x60DF250B, mask=0xF0, frame=24, registers=dict(a0=0, a1=table, d0=473, d1=count))
        expected = (label + '\0').encode('utf-16le')
        require(m.read(text_buffer, 2) == b'\x05\0' and
                m.read(text_buffer + 8, len(expected)) == expected and
                m.read(text_buffer + 74, 6) == b'\xa5' * 6,
                f'actual native function label at {table:#x} differs')
    del m.shells[0x4700115E]


def button_actions(m):
    m.set_release(True)
    for fn in (44, 568, 34, 3200):
        require(m.native_value(0x60CC885C, fn, mask=0xC0) != 14, 'stock key maps to 20M')
    require(m.native_value(0x60CC885C, 473, mask=0xC0) == 14, 'missing 20M action')
    for event in (0x0100002e, 0x01000030, 0x01000031, 0x0100002f):
        m.rec_key(event, wrapped=True)
    require(len(m.shots) == 1, 'AEL/AFL did not submit exactly once')


def jpeg_subjob(m, aspect, expected):
    m.write(JOB + 283, bytes([aspect]))
    m.write(JOB + 298, bytes([1]))
    m.write(CAP + 24028, pack('<H', 11))
    observed = []
    def worker():
        require(m.regs['a0'] == JOB, 'wrong JPEG subjob')
        observed.append(unpack('<H', m.read(CAP + 24028, 2))[0])
        m.ret(0)
    m.shells[0x603EBB09] = worker
    m.replay(0x603E608A, mid=True, stop=(0x603E608F,), registers=dict(a0=JOB, a3=JOB))
    require(observed == [expected] and m.regs['sp'] == SP and
            m.read(CAP + 24028, 2) == pack('<H', 11), 'JPEG override escaped its job')
    del m.shells[0x603EBB09]


def raw_crop(m):
    # Run the installed branches with native frame sizes. Model the physical
    # copy and compressor, inspecting the actual first line and ORF arguments.
    m.add('crop_job', JOB, bytes(320))
    m.add('crop_capture', CAP, bytes(27332))
    m.word_set(JOB + 28, CAP)
    m.write(JOB + 194, pack('<H', 0x1001))
    m.write(CAP + 24042, pack('<H', 100))
    jpeg_subjob(m, 1, 11)
    m.write(CAP + 24042, pack('<H', 200))
    for aspect, expected in enumerate(((2592, 1944), (2592, 1728), (2592, 1460), (1944, 1944)), 1):
        jpeg_subjob(m, aspect, 20)
        require(tuple(m.native_value(fn, aspect, index=20, mask=0, frame=0)
                      for fn in (0x603F0A04, 0x603F0A18)) == expected, 'native JPEG size differs')
    m.write(CAP + 4172, pack('<II', 5184, 3888))
    m.write(CAP + 4188, pack('<HHHH', 16, 0, 16, 0))
    m.add('copy_return', 0x47001052, bytes.fromhex('dff01c'), 'rx')
    m.shells[0x600313EF] = lambda: m.ret(0)
    out = 0xb8000000
    pool = 0xa6000000
    released = []
    def release():
        released.append(m.regs['d0'])
        m.ret(0)
    m.shells[0x603ECBE1] = release
    for aspect, zoom, width, height in ((1, 100, 5184, 3888), (2, 100, 5184, 3456),
                                        (1, 200, 2592, 1944), (3, 200, 2592, 1460),
                                        (4, 100, 3888, 3888), (4, 100, 5184, 3888)):
        m.shells[0x603ECB42] = lambda: m.ret(pool if width == 3888 else 0)
        m.write(CAP + 24042, pack('<H', zoom))
        m.write(CAP + 24138, bytes([aspect]))
        m.write(CAP + 5202, bytes([aspect, 1]))
        m.write(CAP, pack('<II', 5200, 3904))
        m.replay(0x603F0D71, mid=True, stop=(0x603F0D82,), registers=dict(a0=JOB))
        sp = m.regs['sp']
        require(sp == SP - 148, 'ORF worker stack layout changed')
        req = sp + 52
        m.word_set(sp + 12, req)
        m.write(req, pack('<IIIHHBB', RAW_BASE, out, RAW_BYTES, 5200, 3904, 12, 0))
        x = (5184 - width) // 40 * 20
        y = (3888 - height) // 2
        pitch = (5200 - 2*x) // 20 * 32
        size = pitch * (height + 16)
        src = RAW_BASE + y*8320 + x//20*32
        dest = pool if width == 3888 else out+RAW_BYTES-size
        if x:
            def first_row():
                require((m.regs['a0'], m.regs['a1'], m.regs['d0']) == (dest, src, pitch),
                        'wrong centered Bayer copy or row width')
                del m.shells[0x47001052]
                m.ret(0)
            m.shells[0x47001052] = first_row
        m.replay(0x603F0E37, mid=True, stop=(0x60BB33F8,), registers=dict(sp=sp, a0=req, a3=JOB))
        require(m.regs['a0'] == req and unpack('<IIIHH', m.read(req, 16)) ==
                (dest if x else src, out, size, 5200-2*x, height+16),
                f'wrong compressor request for aspect {aspect}, zoom {zoom}')
        header_sp = sp - 16 - 948
        saved = m.read(CAP, 5212)
        def serialize():
            require(m.regs['a0'] == CAP and m.regs['a1'] == out and
                    (m.word(CAP), m.word(CAP+4), m.word(CAP+4172), m.word(CAP+4176)) ==
                    (5200-2*x, height+16, width, height), 'ORF dimensions differ from compressor')
            if (width, height) != (5184, 3888):
                require(unpack('<4H', m.read(CAP+5204, 8)) == (0, 0, width-1, height-1) and
                        unpack('<H', m.read(CAP+4188, 2))[0] == 16 + (5184-width)//2-x,
                        'wrong active frame')
            m.ret(0)
        m.shells[0x60300070] = serialize
        m.replay(0x603F1AF5, mid=True, stop=(0x603F1AFC,), registers=dict(sp=header_sp, a0=CAP, a1=out))
        require(m.regs['sp'] == header_sp and m.read(CAP, 5212) == saved, 'crop leaked into JPEG metadata')
        m.replay(0x603F105D, mid=True, stop=(0x603F0D76,), registers=dict(sp=sp))
        require(m.regs['sp'] == SP, 'ORF job stack not restored')
    require(released == [pool], 'workspace leaked or retired twice')


def cached_pixel_shift(m, expected):
    # The two exposure readers keep startup pointers to the stock byte.
    # Run their real native getter with those pointers still set to zero data.
    m.add('texp_packet', EXPOSURE_PACKET, bytes(72))
    m.add('texp_high_res_data', CACHED_FLAG, b'\x00')
    m.add('texp_high_res_cache', 0x622A0B74, pack('<I', CACHED_FLAG))
    m.add('texp_f101_cache', 0x622A0AE8, pack('<I', CACHED_FLAG))
    m.add('param_override_flag', 0xA26FFA84, bytes(2))
    lookup = m.shells.pop(0x6005D924)
    try:
        m.replay(0x60427CEE, mid=True, stop=(0x60427D05,), registers=dict(a3=EXPOSURE_PACKET))
        require(m.read(EXPOSURE_PACKET + 61, 1) == bytes([expected]),
                'exposure packet did not see the expected High Res flag')
        m.replay(0x60429B02, mask=0x80, frame=8)
        require(m.regs['d0'] == expected, 'exposure readiness did not see the expected High Res flag')
        require(m.word(0x622A0B74) == CACHED_FLAG and m.read(CACHED_FLAG, 1) == b'\x00',
                'Rec changed the cached property for later captures')
    finally:
        m.shells[0x6005D924] = lookup


def prepare_capture(m, sym):
    m.set_release(True)
    m.select_drive(0)
    m.set_property(758, 0)
    m.set_property(19, 5)
    m.set_property(10, 1)
    m.rec_key(hdr['KEY_PRESS'], wrapped=True)
    m.rec_key(hdr['KEY_RELEASE'])
    require(len(m.shots) == 1, 'the Rec tap did not post exactly one command')
    m.flash_up = True
    require(m.capture() == hdr['CAPTURE_REPLY'] and m.word(sym('_ep7hr_capture_owner')) == 0,
            'Rec enabled an electronic burst with the built-in flash up')
    m.flash_up = False
    require(m.capture(complete_guard=True) == hdr['STANDBY_GUARD_RETURN'], 'Rec RAW did not reach standby release')
    require(m.word(sym('_ep7hr_capture_owner')) == SHOOTER and (m.word(SEQUENCE) & 0x14201) == 0x14001 and
            m.hdr_settings() == (0, 0, 0, 1), 'the marked request did not arm the electronic High Res sequence')
    effective = tuple(m.word(hdr['PROPERTIES'] + sid * 4) for sid in (10, 166, 764, 1493, 1555))
    require(effective == (1, 0, 1, 2, 1), 'Rec changed quality or failed to select electronic shutter')
    require(m.word(hdr['PROPERTIES'] + 19 * 4) == 0, 'burst left the review timer active')
    # Run the native capture-time snapshot, including its separate +416 timer.
    m.set_property(27, 0)
    m.add('review_snapshot', 0x19410500, bytes(424))
    m.replay(0x6088A703, mask=0x20, frame=8, registers=dict(a0=0x19410500))
    require(m.word(0x19410500 + 416) == 0, 'review snapshot retained a wait')
    cached_pixel_shift(m, 1)
    controller = hdr['CONTROLLER']
    m.word_set(SP + 4, controller)
    m.replay(0x602A47A7, mid=True, stop=(0x602A47FF,), registers=dict(a0=controller))
    require(m.read(controller + 1998, 1) == b'\x02', 'the actual shutter parameter remained mechanical')

    m.add('exif_capture', CAP, bytes(24832))
    for quality, companion, native_format in ((4, 0, 2), (3, 0, 1), (1, 1, 5), (1, 0, 0)):
        m.set_property(10, quality)
        m.set_property(22, companion)
        m.replay(0x602A7EE7, mid=True, stop=(0x602A7F73,), registers=dict(d3=CAP))
        require(m.read(CAP + 24012, 2) == pack('<H', quality) and
                m.read(CAP + 23920, 2) == pack('<H', native_format),
                'native capture did not freeze the selected format')
    m.exit_standby()
    require(m.finish_focus() == 20 and not m.ready_requests_af(), 'Rec discarded the release or requested AF')
    m.replay(0x609319A8, registers=dict(a0=SHOOTER))
    require(m.word(SHOOTER + 792) == 15, 'native app did not select TakePicAutoStart')

    # Exercise the actual parameter lookup and the take-side caller of it.
    lookup = m.shells.pop(0x6005D924)
    m.replay(0x602A72D5, mid=True, stop=(0x602A7318,))
    require(m.regs['d3'] == 4, 'native take parameters did not choose continue mode 4')
    m.shells[0x6005D924] = lookup

    m.add('take_request', 0x1940E000, bytes(32))
    m.add('take_request_owner', 0x6223CF84, pack('<I', 0x1940E000))
    m.add('take_continue_mode', 0x6223DABC, b'\x04')
    m.add('held_queue', 0x6223E0A0, pack('<I', 0x1940F000))
    m.replay(0x602A4FCA, mid=True, stop=(0x602A4FD0,))
    require(m.read(0x1940E000 + 18, 2) == pack('<H', len(FRAME_IDS)) and m.regs['a0'] == 0x1940F000,
            'native proxy could request more than four RAW frames')
    m.replay(0x60298F32, mid=True, stop=(0x60298F38,), registers=dict(d0=4, d2=0))
    require(m.regs['d2'] == 1, 'Rec exceeded the four-command limit')
    m.replay(0x601158CB, mid=True, stop=(0x601158D1,), registers=dict(a1=18))
    require(m.regs['a1'] == 0x601A9C3C, 'Rec sent a moving sensor offset')

    m.add('frame_group', FRAME_TABLE, bytes(26 * 24))
    m.write(FRAME_TABLE + FRAME_IDS[0] * 24, pack('<HH', 7, 0x4f01))
    early = []
    m.shells[sym('_ep7hr_progress')] = lambda: (early.append(m.regs['d0']), m.ret(0))
    m.shells[sym('_ep7hr_progress_clear')] = lambda: (early.append(0), m.ret(0))
    review = (0x6031D1BD, 0x6031D22F)
    require(m.replay(0x6031D1B7, mid=True, stop=review) == review[1], 'burst review covers progress')
    for i in range(len(FRAME_IDS)):
        m.replay(m.word(0x6042D76C), stop=(0x602A0D95,))
        require(bool(m.word(SEQUENCE) & 0x4000) == (i + 1 < len(FRAME_IDS)), 'capture cleared High Res at the wrong time')
    require(early == [8], 'the last take did not show progress without a shutter event')
    m.restore_standby()
    require(m.word(hdr['PROPERTIES'] + 19 * 4) == 5, 'normal review timer not restored')
    require(early == [8] and m.replay(0x6031D1B7, mid=True, stop=review) == review[1],
            'standby cleared progress before the first queued record')
    require(m.word(sym('_ep7rec_status')) == 19, 'standby cleanup hid the final-take milestone')
    cached_pixel_shift(m, 0)


def completion_controller(m, sym):
    require(not m.word(sym('_ep7hr_capture_owner')) and not m.word(SEQUENCE) & 0x4000,
            'late completion fixture still owns the capture')
    stops = (0x609425E4, 0x609166E4)
    previous = m.word(SHOOTER + 716)
    m.word_set(SHOOTER + 716, 0)
    require(m.replay(0x60942579, mid=True, stop=stops, registers=dict(a3=SHOOTER)) == stops[0],
            'late completion with no controller entered native release')
    m.word_set(SHOOTER + 716, hdr['CONTROLLER'])
    require(m.replay(0x60942579, mid=True, stop=stops, registers=dict(a3=SHOOTER)) == stops[1] and
            m.regs['a0'] == hdr['CONTROLLER'], 'completion lost a valid controller')
    m.word_set(SHOOTER + 716, previous)


def seed_record_jobs(m):
    for name, address, length in (('first_job', JOB, 320),
                                  ('unrelated_job', NEXT_JOB, 288),
                                  ('native_new_file_request', REQUEST, 32), ('dcf_file_node', NODE, 64),
                                  ('frame_group', FRAME_TABLE, 26 * 24),
                                  ('record_cancel', CANCEL_TABLE, 216 * 3)):
        m.add(name, address, bytes(length))
    require(m.read(CAP + 24776, 1) == b'\x00', 'fixture depends on the stock High Res take kind')
    for i, frame_id in enumerate(FRAME_IDS[:-1]):
        # The reference has the auxiliary allocation. RAW and EXIF are
        # already attached to the following frames without that allocation.
        m.write(FRAME_TABLE + frame_id * 24, pack('<HH', 7 if i == 0 else 5, 0x4F01 + i))
    for context, frame_id in ((JOB, FRAME_IDS[0]), (NEXT_JOB, 1)):
        m.word_set(context + 28, CAP)
        m.word_set(context + 56, frame_id)
        m.write(context + 194, pack('<H', 0x1001))
        m.write(context + 280, bytes([RECORD_KIND]))


def record_capture(m, sym, reject=False, tele=False):
    seed_record_jobs(m)
    if tele:
        m.write(CAP + 24042, pack('<HB', 200, 1))
    # The native ROM halfword gives the mailbox ID. This fixture models its status only.
    mailbox = unpack('<H', m.read(0x60040D70, 2))[0]
    waits, progress = [], []

    def finish_late_allocation():
        if m.regs['d0'] == 10:
            m.ret(0)
            return
        require(m.regs['d0'] == 25 and m.word(sym('_ep7hr_writing')) == 1 and
                m.read(JOB + 194, 2) == pack('<H', 0x1001),
                'waiting for the group exposed a partial native job')
        waits.append(m.regs['d0'])
        require(len(waits) <= 2, 'the record task ignored the completed late allocation')
        flags = 1 if len(waits) == 1 else 5
        m.write(FRAME_TABLE + FRAME_IDS[-1] * 24, pack('<HH', flags, 0x4F00 + len(FRAME_IDS)))
        m.ret(0)

    m.shells[0x600313EF] = finish_late_allocation
    m.shells[sym('_ep7hr_progress')] = lambda: (progress.append(m.regs['d0']), m.ret(0))
    m.replay(0x603E14EF, mid=True, stop=(0x603E14F4,), registers=dict(a2=NEXT_JOB, a3=CAP))
    require(not waits and not progress, 'an unrelated record job claimed the burst')

    strip = 0xa1950000
    strip_bytes = 4 * (4160 if tele else 8320)
    work = strip - 0x40000000
    m.add('strip', work, bytes([37]) * strip_bytes)

    def allocate():
        if m.regs['d0'] == 3 * (strip_bytes + 16384):
            m.ret(0)  # Exercise the single-core low-memory fallback.
            return
        require((m.regs['d0'], m.regs['a1']) == (strip_bytes + 16384, 3), 'incorrect strip allocation')
        m.ret(strip)

    depth = iter((0, 1, 2, 3) if tele else (3,))
    def queue_status():
        require(m.regs['d0'] & 0xFFFF == mailbox, 'wrong mailbox')
        m.word_set(m.regs['a0'] + 4, next(depth))
        m.ret(0)

    attempts = []

    def align():
        if tele:
            require(unpack('<6I', m.read(m.regs['d0'], 24)) == (5200, 3904, 1304, 980, 3896, 2924),
                    'tele registration must use the central native view')
        order = (1, 2, 3, 0) if not attempts else (2, 3, 0)
        addresses = tuple(RAW_BASE - 0x40000000 + i * RAW_BYTES for i in order)
        require(m.word(m.regs['sp'] + 12) == len(order) and
                unpack(f'<{len(order)}I', m.read(m.regs['d1'], len(order) * 4)) == addresses,
                'registration did not retry the fourth candidate with another reference')
        attempts.append(order)
        model = m.word(m.regs['sp'] + 20)
        if reject or len(attempts) == 1:
            m.ret(1)
        else:
            m.write(model, pack('<IIiiiIiiiIiii', 3, addresses[0], 0, 0, 0,
                                addresses[1], 1, -5, 0, addresses[2], -1, 3, 0))
            m.ret(3)

    stripes, sweeps = [], []
    stripe_entry = sym('_ep7hr_merge_stripe')

    def stripe():
        first, last, reverse, output = unpack('<4I', m.read(m.regs['sp'] + 12, 16))
        require(m.regs['d1'] == work and reverse == 1 and
                output == RAW_BASE + (1 if tele else 3) * RAW_BYTES,
                'tele must use a spare frame, regular negative shift must reverse into the fourth slot')
        require(m.word(CANCEL_TABLE + RECORD_KIND * 216 + FRAME_IDS[3] * 8) == 1,
                'partly reconstructed slot was exposed to native save')
        stripes.append((first, last))
        m.ret(0)

    m.shells.update({0x6003483E: queue_status, 0x603ECB42: allocate, 0x603ECBE1: lambda: m.ret(0),
                     sym('_ep7_handheld_prepare'): align, stripe_entry: stripe,
                     sym('_ep7hr_sweep'): lambda: (sweeps.append(m.regs['d0']), m.ret(0)),
                     sym('_ep7hr_progress'): lambda: (progress.append(m.regs['d0']), m.ret(0)),
                     sym('_ep7hr_progress_clear'): lambda: (progress.append(0), m.ret(0))})

    if tele:
        m.shells[sym('_ep7hr_copy_composite')] = lambda: m.ret(27)
    first_job = m.read(JOB, 288)
    m.replay(0x603E14EF, mid=True, stop=(0x603E14F4,), registers=dict(a2=JOB, a3=CAP), service_limit=200)
    require(attempts == [(1, 2, 3, 0), (2, 3, 0)], 'the alternate registration was not exercised')
    if reject:
        require(m.word(sym('_ep7rec_status')) == 17 and progress == [12, 16, 32, 0] and not stripes,
                'a rejected burst proceeded into reconstruction')
        for handle in FRAME_IDS:
            m.replay(0x603E06D5, mask=0x80, frame=16, registers=dict(d0=RECORD_KIND, d1=handle))
            require(m.regs['d0'] == 1, 'a rejected source escaped to native save')
        return
    require(waits == [25, 25], 'late frame was not fully allocated before merge')
    require(sweeps == [strip + strip_bytes - 0x40000000] * 2, 'missing cache sweep before or after cached reads')
    height = 1944 if tele else 3904
    require(stripes == [(y, min(y + 128, height)) for y in range(0, height, 128)], 'merge skipped rows')
    admission = [12, 16, 21, 26] if tele else [12, 16]
    require(progress == admission + [32, 52] + [52 + 220 * last // height for _, last in stripes] + [320, 0],
            'bar does not follow reconstruction')
    require(m.read(JOB, 288) == first_job, 'handoff changed the native job')
    for index, handle in enumerate(FRAME_IDS):
        m.replay(0x603E06D5, mask=0x80, frame=16, registers=dict(d0=RECORD_KIND, d1=handle))
        require(m.regs['d0'] == int(index < 3), 'native save must retain only the composite')
    require(m.word(sym('_ep7rec_status')) == 27, 'handoff was reported as a completed file write')
    require(m.replay(0x6031D1B7, mid=True, stop=(0x6031D1BD, 0x6031D22F)) == 0x6031D1BD,
            'ordinary native review stayed disabled after merge')
    if tele:
        require(m.read(CAP + 24042, 3) == pack('<HB', 200, 1), 'first source lost zoom')
        m.word_set(JOB + 56, FRAME_IDS[-1])
        m.replay(0x603E14EF, mid=True, stop=(0x603E14F4,), registers=dict(a2=JOB, a3=CAP))
        require(m.read(CAP + 24042, 3) == pack('<HB', 200, 1), 'composite lost the ORF crop')
        jpeg_subjob(m, 1, 20)
        return
    del m.shells[stripe_entry]
    # Execute one real copy and lose ownership during its yield.
    output = RAW_BASE + 3 * RAW_BYTES + 3900 * 8320
    m.add('fourth_frame_tail', output, bytes(strip_bytes))
    rows = []
    def render():
        dest, first, last, tolerance, scratch = unpack('<5I', m.read(m.regs['sp'] + 12, 20))
        require(dest == work and tolerance == 22 and scratch == work + strip_bytes,
                'wrong strip renderer arguments')
        rows.append((first, last))
        m.ret(1)
    slot = FRAME_TABLE + FRAME_IDS[3] * 24
    m.shells[sym('_ep7_handheld_render_rows_scratch')] = render
    m.shells[0x600313EF] = lambda: (m.write(slot, bytes(4)), m.ret(0))
    m.write(SP + 12, pack('<4I', 0, 8, 1, RAW_BASE + 3 * RAW_BYTES))
    m.replay(stripe_entry, registers=dict(d0=0, d1=work))
    require(rows == [(3900, 3904)] and m.read(output, strip_bytes) == bytes([37]) * strip_bytes and
            m.regs['d0'] == 20, 'strip copy or ownership check after yield failed')
    effective = tuple(m.word(hdr['PROPERTIES'] + sid * 4) for sid in (10, 166, 764, 1493, 1555))
    require(m.word(sym('_ep7hr_capture_owner')) == 0 and m.word(hdr['TRIGGER']) == 0 and
            m.hdr_settings() == (0, 0, 0, 0) and m.drive == 0 and effective == (1, 0, 0, 0, 0) and
            m.word(SEQUENCE) & 0x14001 == 0 and
            m.ready_requests_af(), 'Rec left ordinary capture in the burst mode')
    m.replay(0x60298F32, mid=True, stop=(0x60298F38,), registers=dict(d0=4, d2=0))
    require(m.regs['d2'] == 1, 'ordinary capture request backpressure changed')


def progress_graphics(m, sym):
    surfaces = (0x19410400, 0x19410500)
    m.add('overlay_surfaces', 0x6246AAA8, pack('<6I', 1, 2, 3, 4, *surfaces))
    m.add('display_state', 0x61FB2938, bytes(56))
    m.write(0x61FB2954, pack('<H', 0x100))  # Stock masks the progress plane.
    m.word_set(0x61FB2968, 1)                # Stock submits the second display too.
    rectangles, copies, batches, presents = [], [], [], []

    def rectangle():
        height, color, layer = unpack('<III', m.read(m.regs['sp'] + 92 + 4, 12))
        require(layer == 2, 'the progress bar touched another overlay layer')
        rectangles.append((m.regs['a0'], m.regs['d0'], m.regs['d1'], m.regs['a1'], height, color))
        m.ret(0)

    def clear():
        width, height, x, y, layer = unpack('<5I', m.read(m.regs['sp'] + 108 + 4, 20))
        require(layer == 2 and (m.regs['d0'], m.regs['d1']) == (336, 540) and
                m.regs['a0'] == m.regs['a1'], 'the clear did not copy from the transparent off-screen rows')
        copies.append((x, y, width, height, m.regs['a0']))
        m.ret(0)

    def present():
        desc = m.regs['a0']
        presents.append((m.word(desc + 60), unpack('<3I', m.read(desc + 28, 12))))
        m.regs['pc'] = sym('ep7dr_hr_screen_layer_bridge')  # Native tail call keeps this return frame.
        m.ret(0)

    m.shells.update({0x6006D157: lambda: m.ret(6), 0x60D129D0: rectangle, 0x60D12ADF: clear,
                     0x6079BAD5: lambda: (batches.append(True), m.ret(0)),
                     0x6079BB4A: lambda: (batches.append(False), m.ret(0)),
                     0x6079A69D: present, 0x60E9E15C: lambda: m.ret(0),
                     0x60E9EBBD: lambda: m.ret(0), 0x60D139E4: lambda: m.ret(0)})
    # Run the real graphics code once, separately from the tested row updates.
    del m.shells[sym('_ep7hr_progress')]
    del m.shells[sym('_ep7hr_progress_clear')]
    m.replay(sym('_ep7hr_progress'), registers=dict(d0=160))
    m.replay(sym('_ep7hr_progress_clear'))
    require(len(rectangles) == 12 and all((s, 338, 240, 20, 160, 2) in rectangles for s in surfaces),
            'the rotated 50% fill did not reach both display surfaces')
    require(copies == [(336, y, 24, min(56, 402 - y), s)
                       for y in range(78, 402, 56) for s in surfaces],
            'the rotated progress bar was not fully cleared')
    require(batches == [True, False, True, False], 'overlay batches remained open')
    require(presents == [(0, (0, 0, surfaces[1])), (1, (0, 0, surfaces[1])),
                         (0, (0, 0, 0)), (1, (0, 0, 0))],
            'masked or blackout displays did not show and retire the front progress layer')
    require(m.read(0x61FB2954, 2) == pack('<H', 0x100) and
            m.read(0x61FB2938, 1) == b'\0', 'progress changed the native GUI mask or buffer index')


def parallel_workers(m, sym, tele=False):
    rows = (644, 1292, 1940) if tele else (1296, 2596, 3900)
    stride, pitch = 8320, 4160 if tele else 8320
    part = 4 * pitch
    def offset(y):
        return (y + 980) * stride if tele else y * stride
    def committed(value):
        row = bytes([value]) * pitch
        return (bytes(2080) + row + bytes(2080)) * 4 if tele else row * 4
    work, stack = 0x19500000, 0x19410440
    spacing = part + 16384
    bands = sym('_ep7hr_bands')
    commit = sym('_ep7hr_copy_composite')
    source = tuple(RAW_BASE - 0x40000000 + i * RAW_BYTES for i in (1, 2, 3))
    m.add('parallel_stack', stack, pack('<IIiiiIiiiIiii', 3, source[0], 0, 0, 0,
                                       source[1], 6, -5, 100, source[2], -7, 3, -120))
    for i, y in enumerate(rows):
        m.add(f'worker_strip_{i}', work + i * spacing, bytes([31 + i]) * part)
        m.add(f'staging_rows_{i}', RAW_BASE + offset(y), bytes(4 * stride))
    last_slot = FRAME_TABLE + FRAME_IDS[3] * 24
    m.write(last_slot, pack('<HH', 5, 0x4F04))
    dispatches, events = [], []
    dispatch = 0x60056716

    def send():
        cpu, ticket = m.regs['d0'], m.regs['a1']
        require(cpu == len(dispatches) + 1 and ticket & 3 == cpu, 'invalid native worker argument')
        dispatches.append(ticket)
        if cpu == 1:
            # Replay the stock same-core call entry for the first worker.
            m.word_set(0x8050, cpu)
            m.word_set(bands + 16 + 8, rows[1])
            del m.shells[dispatch]
        else:
            # The other CPU accepts the request but doesn't start in time.
            m.word_set(bands + 8, rows[0])
            m.word_set(bands + 32 + 8, rows[2])
            m.ret(0)

    def render():
        if tele:
            dest = m.regs['d1']
            y, scratch = unpack('<2I', m.read(m.regs['sp'] + 12, 8))
        else:
            dest, y, last, tolerance, scratch = unpack('<5I', m.read(m.regs['sp'] + 12, 20))
            require((last, tolerance) == (y + 4, 22), 'wrong native band extent')
        band = rows.index(y)
        require((dest, scratch) == (work + band * spacing, dest + part),
                'worker read another band or used its scratch buffer')
        events.append(band)
        m.shells[dispatch] = send
        m.ret(1)

    def finish():
        require(events == [1, 0, 2] and all(m.word(bands + 16 * i + 4) == 0 for i in range(3)),
                'final copy started with an incomplete or active worker')
        for i, y in enumerate(rows):
            require(m.read(RAW_BASE + offset(y), 4 * stride) == committed(31 + i),
                    'worker did not write its complete stage rows in the unused first slot')
        m.ret(27)

    def delay():
        m.word_set(0x8050, 0)
        m.ret(0)

    m.shells.update({dispatch: send, sym('_ep7hr_progress'): lambda: m.ret(0),
                     0x600313EF: delay, commit: finish})
    m.shells[sym('_ep7_handheld_tele_rows' if tele else '_ep7_handheld_render_rows_scratch')] = render
    m.word_set(SP + 12, RAW_BASE)
    m.replay(sym('_ep7hr_reconstruct_parallel'), registers=dict(d0=stack, d1=work), service_limit=60)
    require(m.regs['d0'] == 27 and m.regs['sp'] == SP, 'parallel merge failed to hand off')
    m.replay(sym('_ep7hr_worker_run'), registers=dict(d0=dispatches[1]))
    require(events == [1, 0, 2], 'a revoked callback accessed released frame buffers')

    # Verify the final transfer itself and an ownership change at its yield.
    m.add('staging_first_cached', RAW_BASE - 0x40000000 + offset(0), bytes([78]) * (4 * stride))
    final = RAW_BASE + 3 * RAW_BYTES + offset(0)
    m.add('fourth_first_strip', final, bytes(4 * stride))
    m.shells[0x600313EF] = lambda: (m.write(last_slot, bytes(4)), m.ret(0))
    del m.shells[commit]
    m.replay(commit, registers=dict(d0=0x40000000))
    require(m.regs['d0'] == 20 and m.read(final, 4 * stride) == committed(78),
            'final copy missed the native fourth slot or continued after ownership loss')


def inspect(directory, engine, prior_036=None, prior_038=None):
    report = json.loads((directory / 'report.json').read_text())
    require(report.get('rec_handheld'), 'handheld firmware build is required')
    symbols = json.loads((directory / 'symbols.json').read_text())

    def sym(name):
        return int(symbols[name]['address'], 16)

    m = HandheldReplay((directory / report['image']).read_bytes(), engine)
    for requested, active in ((1, 1), (1, 0), (0, 0)):
        startup_zoom(HandheldReplay(m.regions['candidate'].data, engine), requested, active)
    menu_label(m)
    button_actions(HandheldReplay((directory / report['image']).read_bytes(), engine))
    raw_crop(HandheldReplay((directory / report['image']).read_bytes(), engine))
    prepare_capture(m, sym)
    completion_controller(m, sym)
    record_capture(m, sym)
    progress_graphics(m, sym)
    parallel_workers(m, sym)
    tele = HandheldReplay((directory / report['image']).read_bytes(), engine)
    prepare_capture(tele, sym)
    record_capture(tele, sym, tele=True)
    parallel_workers(tele, sym, tele=True)
    failed = HandheldReplay((directory / report['image']).read_bytes(), engine)
    failed.add('exif_capture', CAP, bytes(24832))
    failed.word_set(sym('_ep7hr_capture_owner'), SHOOTER)
    record_capture(failed, sym, reject=True)
    if prior_036:
        old = json.loads((prior_036 / 'report.json').read_text())
        require(old['release'] == '036', 'expected firmware 036 for the regression check')
        before = HandheldReplay((prior_036 / old['image']).read_bytes(), engine)
        old_symbols = json.loads((prior_036 / 'symbols.json').read_text())
        before.word_set(int(old_symbols['_ep7hr_capture_owner']['address'], 16), SHOOTER)
        cached_pixel_shift(before, 0)
    if prior_038:
        old = json.loads((prior_038 / 'report.json').read_text())
        require(old['release'] == '038', 'expected firmware 038 for the regression check')
        before = HandheldReplay((prior_038 / old['image']).read_bytes(), engine)
        old_symbols = json.loads((prior_038 / 'symbols.json').read_text())
        before.word_set(int(old_symbols['_ep7hr_capture_owner']['address'], 16), SHOOTER)
        before.add('exif_capture', CAP, bytes(24832))
        before.write(CAP + 23920, pack('<H', 2))
        seed_record_jobs(before)
        before.add('frame_manager_queue', FRAME_TABLE + 26 * 24, bytes(24))
        before.replay(0x603E14EF, mid=True, stop=(0x603E14F4,), registers=dict(a2=JOB, a3=CAP))
        require(before.word(int(old_symbols['_ep7rec_status']['address'], 16)) == 20 and
                before.read(JOB + 194, 2) == pack('<H', 0x1001),
                '038 did not reproduce the frame group rejection')
    return dict(status='passed', hash_checks_performed=False, hardware_executed=False,
                boot_tele_reset_once=True, masked_tele_reset=True,
                native_rec_labels=True, native_button_options=[47, 48], help_bounds=True, ael_tap=True,
                jpeg_size_restored=True, tele_input_view=True, tele_spare_slot=True, tele_native_crop_preserved=True,
                tele_three_bands_and_center_only_copy=True,
                native_review_timer_off_and_restored=True, raw_queue_progress=True,
                raw_crop_request_and_header=True, no_workspace_keeps_full_frame=True,
                preserved_quality_formats=[2, 1, 5, 0], flash_up_rejected=True,
                restored_mechanical_jpeg=True, native_auto_start=True,
                native_continue_mode=4, armed_frames=len(FRAME_IDS), fixed_sensor_position=True,
                native_group_handles=list(FRAME_IDS), exposure_cache_scoped=True,
                prior_036_retained_stock_exposure_cache=bool(prior_036),
                group_claimed_with_jpeg_take_kind_zero=True,
                prior_038_group_rejection_replayed=bool(prior_038),
                late_group_joined_in_first_job=True, auxiliary_buffer_not_required=True,
                unrelated_record_job_ignored=True, capture_draws_before_record=True,
                native_cancel_kind=RECORD_KIND, progress_follows_merge_rows=True,
                late_completion_skips_absent_controller=True, tested_reconstruction_rows_per_yield=4,
                portrait_overlay_both_surfaces_and_clear=True,
                progress_submitted_to_masked_display=True,
                parallel_worker_and_delayed_callback_replayed=True,
                alternate_reference_and_fourth_slot_direction_replayed=True,
                rejected_burst_leaves_no_native_save_handles=True,
                native_save_handles=[FRAME_IDS[3]], native_file_write_observed=False,
                reference_suppressed=True, resumed_standby=True,
                modeled=['sensor frame completions', 'RAW contents and fusion results in the record replay',
                         'RTOS mailbox status', 'image compressor and SD filesystem'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('candidate', 'engine', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--prior-036', type=Path)
    parser.add_argument('--prior-038', type=Path)
    args = parser.parse_args()
    args.out.write_text(json.dumps(inspect(args.candidate, args.engine, args.prior_036, args.prior_038),
                                   indent=2) + '\n')
