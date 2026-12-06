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
ORF, COPY, REQUEST, NODE = 0x1940A000, 0x1940B000, 0x1940C000, 0xA2787078
FILE = 0x1940D000
RAW_BASE, RAW_BYTES = 0xB0000000, 0x1EFA000
PATH = b'C:\\DCIM\\100OLYMP\\PC060010.ORF\0'
MERGED = PATH.replace(b'PC060010', b'HC060010')
FRAME_IDS = (3, 7, 8, 10, 11, 15, 20, 25)
RECORD_KIND = 1
PACKED_BYTES = 0x1040000
EXPOSURE_PACKET, CACHED_FLAG = 0x19410100, 0x19410200


class HandheldReplay(Replay):
    flash_up = False

    def __init__(self, image, engine):
        super().__init__(image, engine)
        self.shells.update({0x602C1291: lambda: self.ret(0), 0x602C12F4: lambda: self.ret(0),
                            0x6016548D: lambda: self.ret(int(self.flash_up))})


def menu_label(m):
    # Use the Rec row descriptors that the Button Function settings list uses,
    # plus the picker label list. A relocated table in a different row does
    # not change the selected Rec value that the settings screen displays.
    text_buffer = 0x19410000
    m.add('button_label_text', text_buffer, bytes(80))

    def fill_label():
        m.write(m.regs['a0'], bytes([m.regs['d0']]) * m.regs['d1'])
        m.ret(0)

    m.shells[0x4700115E] = fill_label
    require(m.native_value(0x602B9FDB, 48, index=11) == 473, 'Rec function value did not migrate')
    require(m.native_value(0x602B9F70, 47) == 12, 'AEL assignment list changed')
    require(unpack('<6I', m.read(0x6119A8BC, 24))[:3] == (60, 5, 48), 'Rec picker site refers to a different button')
    rows = []
    for item in (0x611BF734, 0x611CCEA0):
        require(m.word(item) == 48, 'button label item is not Rec')
        rows.append((m.word(item + 12), unpack('<H', m.read(item + 16, 2))[0]))
    rows.append((0x611D78CC, 43))
    for table, count in rows:
        m.word_set(SP + 4, text_buffer)
        m.replay(0x60DF250B, mask=0xF0, frame=24, registers=dict(a0=0, a1=table, d0=473, d1=count))
        expected = 'Handheld 20M\0'.encode('utf-16le')
        require(m.read(text_buffer, 2) == b'\x05\0' and
                m.read(text_buffer + 8, len(expected)) == expected,
                f'actual native function label at {table:#x} differs')
    del m.shells[0x4700115E]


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
    require(effective == (4, 0, 1, 2, 1), 'Rec failed to switch from mechanical JPEG to electronic RAW')
    cached_pixel_shift(m, 1)
    controller = hdr['CONTROLLER']
    m.word_set(SP + 4, controller)
    m.replay(0x602A47A7, mid=True, stop=(0x602A47FF,), registers=dict(a0=controller))
    require(m.read(controller + 1998, 1) == b'\x02', 'the actual shutter parameter remained mechanical')

    m.add('exif_capture', CAP, bytes(24832))
    m.replay(0x602A7EE7, mid=True, stop=(0x602A7F73,), registers=dict(d3=CAP))
    require(m.read(CAP + 24012, 2) == pack('<H', 4) and m.read(CAP + 23920, 2) == pack('<H', 2),
            'native capture parameters did not switch to RAW-only')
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
    require(m.read(0x1940E000 + 18, 2) == pack('<H', 8) and m.regs['a0'] == 0x1940F000,
            'native proxy could request more than eight RAW frames')
    m.replay(0x60298F32, mid=True, stop=(0x60298F38,), registers=dict(d0=4, d2=0))
    require(m.regs['d2'] == 0, 'Rec retained the stock four-command backpressure')
    m.replay(0x601158CB, mid=True, stop=(0x601158D1,), registers=dict(a1=18))
    require(m.regs['a1'] == 0x601A9C3C, 'Rec sent a moving sensor offset')

    for i in range(8):
        m.replay(m.word(0x6042D76C), stop=(0x602A0D95,))
        require(bool(m.word(SEQUENCE) & 0x4000) == (i < 7), 'capture cleared High Res at the wrong time')
    m.restore_standby()
    require(m.word(sym('_ep7rec_status')) == 19, 'standby cleanup hid the eighth-take milestone')
    cached_pixel_shift(m, 0)


def orf_prefix():
    entries = ((256, 5200), (257, 3904), (273, 256), (279, 8192))
    return (b'IIRO' + pack('<IH', 8, len(entries)) +
            b''.join(pack('<HHII', tag, 4, 1, value) for tag, value in entries)).ljust(256, b'\0')


def seed_record_jobs(m):
    for name, address, length in (('first_job', JOB, 288),
                                  ('unrelated_job', NEXT_JOB, 288), ('header_copy', COPY, 256),
                                  ('native_new_file_request', REQUEST, 32), ('dcf_file_node', NODE, 64),
                                  ('frame_group', FRAME_TABLE, 26 * 24),
                                  ('record_cancel', CANCEL_TABLE, 216 * 3)):
        m.add(name, address, bytes(length))
    m.add('reference_orf', ORF, orf_prefix())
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


def record_capture(m, sym):
    seed_record_jobs(m)
    # The native ROM halfword gives the mailbox ID. This fixture models its status only.
    mailbox = unpack('<H', m.read(0x60040D70, 2))[0]
    waits, progress = [], []

    def finish_late_allocation():
        require(m.regs['d0'] == 25 and m.word(sym('_ep7hr_writing')) == 1 and
                m.read(JOB + 194, 2) == pack('<H', 0x1001),
                'waiting for the group exposed a partial native job')
        waits.append(m.regs['d0'])
        require(len(waits) <= 2, 'the record task ignored the completed late allocation')
        flags = 1 if len(waits) == 1 else 5
        m.write(FRAME_TABLE + FRAME_IDS[-1] * 24, pack('<HH', flags, 0x4F08))
        m.ret(0)

    m.shells[0x600313EF] = finish_late_allocation
    m.shells[sym('_ep7hr_progress')] = lambda: (progress.append(m.regs['d0']), m.ret(0))
    m.replay(0x603E14EF, mid=True, stop=(0x603E14F4,), registers=dict(a2=JOB, a3=CAP))
    require(waits == [25, 25] and m.word(sym('_ep7hr_writing')) == 0 and
            m.word(sym('_ep7rec_status')) == 21 and m.read(JOB + 194, 2) == pack('<H', 0x100C) and
            m.read(JOB + 236, 2) == pack('<H', 8) and
            m.read(JOB + 56, 32) == pack('<8I', *FRAME_IDS),
            'the original RAW job did not wait for and attach the completed group')
    m.word_set(JOB + 136, ORF)
    m.word_set(SP + 24, JOB)
    m.replay(0x603E6827, mid=True, stop=(0x603E682E,), registers=dict(d3=CAP))

    def dcf_path():
        require(m.regs['a0'] == NODE, 'the DCF file node changed')
        m.write(m.regs['a1'], PATH)
        m.ret(0)

    m.shells[0x60615EDF] = dcf_path
    m.word_set(REQUEST + 24, NODE)
    m.word_set(NODE + 8, 0x62200000)  # Directory object shape checked before native path formatting.
    for code in (0x32, 0x33):
        m.write(SP + 12, pack('<II', code, REQUEST))
        m.replay(0x6062FC77, mid=True, stop=(0x6062FC7F,))
    m.replay(0x603E14EF, mid=True, stop=(0x603E14F4,), registers=dict(a2=NEXT_JOB, a3=CAP))
    require(m.word(sym('_ep7rec_status')) == 21 and m.read(JOB + 194, 2) == pack('<H', 0x100C),
            'an unrelated record job took ownership of the RAW group')

    def allocate():
        require((m.regs['d0'], m.regs['a1']) == (256, 3), 'native header buffer allocation changed')
        m.ret(COPY)

    def queue_status():
        require(m.regs['d0'] & 0xFFFF == mailbox, 'record wait used a different mailbox')
        m.word_set(m.regs['a0'] + 4, 6)
        m.ret(0)

    def align():
        require(unpack('<7I', m.read(m.regs['d1'], 28)) == tuple(RAW_BASE + i * RAW_BYTES for i in range(7)),
                'alignment read outside the first seven RAW buffers')
        m.ret(3)

    stripes = []

    def merge_rows():
        destination, first, last, tolerance = unpack('<4I', m.read(m.regs['sp'] + 12, 16))
        require(destination == RAW_BASE + 7 * RAW_BYTES and tolerance == 22, 'merge output overlaps its inputs')
        stripes.append((first, last))
        m.ret(1)

    def compression_start():
        require(m.word(sym('_ep7hr_writing')) == 1, 'a second release could race RAW buffer reuse')
        require(unpack('<IIIHHH', m.read(m.regs['a0'], 18)) ==
                (RAW_BASE + 7 * RAW_BYTES, RAW_BASE + RAW_BYTES, RAW_BYTES, 5200, 3904, 12),
                'native compression saw a non-20M RAW descriptor')
        m.ret(0)

    def compression_wait():
        require(m.regs['d0'] == 10000, 'native compression wait has no deadline')
        m.word_set(m.regs['a0'] + 8, PACKED_BYTES)
        m.ret(0)

    writes = []

    def open_file():
        require(m.read(m.regs['a0'], len(MERGED)) == MERGED, 'merge would overwrite the reference ORF')
        mode = m.read(m.regs['a1'], 2)
        require(mode == b'r\0' or mode == b'wd', 'unexpected merged file open mode')
        m.regs['a0'] = FILE if mode == b'wd' else 0
        m.ret(0)

    def write_file():
        require(m.regs['a1'] == FILE and m.regs['d1'] == 1, 'wrong native fwrite operands')
        writes.append((m.regs['a0'], m.regs['d0']))
        m.ret(1)

    m.shells.update({0x6003483E: queue_status, 0x603ECB42: allocate, 0x603ECBE1: lambda: m.ret(0),
                     sym('_ep7_handheld_prepare'): align, sym('_ep7_handheld_merge_rows'): merge_rows,
                     sym('_ep7hr_progress'): lambda: (progress.append(m.regs['d0']), m.ret(0)),
                     sym('_ep7hr_progress_clear'): lambda: (progress.append(0), m.ret(0)),
                     0x600313EF: lambda: m.ret(0), 0x60BB33F8: compression_start,
                     0x60BB34DF: compression_wait, 0x60634FBC: open_file,
                     0x60635041: write_file, 0x60634FC5: lambda: m.ret(0)})
    # Reuse the native job storage and deliver a different grouped member first.
    m.write(JOB, bytes(288))
    m.word_set(JOB + 28, CAP)
    m.word_set(JOB + 56, FRAME_IDS[2])
    m.write(JOB + 194, pack('<H', 0x1001))
    m.write(JOB + 280, bytes([RECORD_KIND]))
    next_job = m.read(JOB, 288)
    m.replay(0x603E14EF, mid=True, stop=(0x603E14F4,), registers=dict(a2=JOB, a3=CAP), service_limit=150)
    require(stripes == [(y, min(y + 128, 3904)) for y in range(0, 3904, 128)], 'merge skipped rows')
    require(progress == [8, 8, 32, 52] + [52 + 236 * last // 3904 for _, last in stripes] + [304, 320, 0],
            'the wait bar did not follow the completed merge rows and file save')
    require(writes == [(COPY, 256), (RAW_BASE + RAW_BYTES, PACKED_BYTES)], 'merged ORF was not written in full')
    require(m.word(COPY + 54) == PACKED_BYTES and m.read(ORF, 256) == orf_prefix(), 'ORF strip count was not replaced in the copied header only')
    require(m.read(JOB, 288) == next_job, 'handoff changed the reused native job')
    for index in (0, 2):
        # The stock record task reads the actual flag by Kind and frame handle.
        m.replay(0x603E06D5, mask=0x80, frame=16,
                 registers=dict(d0=RECORD_KIND, d1=FRAME_IDS[index]))
        require(m.regs['d0'] == int(index != 0), 'native cancel lookup did not preserve the reference job')
    require(m.read(CANCEL_TABLE, 216) == bytes(216) and
            m.read(CANCEL_TABLE + 216 * 2, 216) == bytes(216), 'other native cancellation banks changed')
    require(m.word(sym('_ep7rec_status')) == 16, 'merged save did not finish')
    effective = tuple(m.word(hdr['PROPERTIES'] + sid * 4) for sid in (10, 166, 764, 1493, 1555))
    require(m.word(sym('_ep7hr_capture_owner')) == 0 and m.word(hdr['TRIGGER']) == 0 and
            m.hdr_settings() == (0, 0, 0, 0) and m.drive == 0 and effective == (1, 0, 0, 0, 0) and
            m.word(SEQUENCE) & 0x14001 == 0 and
            m.ready_requests_af(), 'Rec left ordinary capture in the burst mode')
    m.replay(0x60298F32, mid=True, stop=(0x60298F38,), registers=dict(d0=4, d2=0))
    require(m.regs['d2'] == 1, 'ordinary capture request backpressure changed')


def progress_graphics(m, sym):
    surfaces = (0x19410400, 0x19410500)
    m.add('overlay_surfaces', 0x6246AAB8, pack('<II', *surfaces))
    rectangles, copies, batches = [], [], []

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

    m.shells.update({0x6006D157: lambda: m.ret(6), 0x60D129D0: rectangle, 0x60D12ADF: clear,
                     0x6079BAD5: lambda: (batches.append(True), m.ret(0)),
                     0x6079BB4A: lambda: (batches.append(False), m.ret(0))})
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


def inspect(directory, engine, prior_036=None, prior_038=None):
    report = json.loads((directory / 'report.json').read_text())
    require(report.get('rec_handheld'), 'handheld firmware build is required')
    symbols = json.loads((directory / 'symbols.json').read_text())

    def sym(name):
        return int(symbols[name]['address'], 16)

    m = HandheldReplay((directory / report['image']).read_bytes(), engine)
    menu_label(m)
    prepare_capture(m, sym)
    record_capture(m, sym)
    progress_graphics(m, sym)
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
                native_rec_labels=True, temporary_electronic_raw=True, flash_up_rejected=True,
                restored_mechanical_jpeg=True, native_auto_start=True,
                native_continue_mode=4, armed_frames=8, fixed_sensor_position=True,
                native_group_handles=list(FRAME_IDS), exposure_cache_scoped=True,
                prior_036_retained_stock_exposure_cache=bool(prior_036),
                group_claimed_with_raw_only_take_kind_zero=True,
                prior_038_group_rejection_replayed=bool(prior_038),
                late_group_joined_in_first_job=True, auxiliary_buffer_not_required=True,
                unrelated_record_job_ignored=True, reused_out_of_order_job_accepted=True,
                native_cancel_kind=RECORD_KIND, progress_follows_merge_rows=True,
                portrait_overlay_both_surfaces_and_clear=True,
                compressor_bayer=[5200, 3904, 12], merged_output_path=MERGED[:-1].decode(),
                reference_preserved=True, resumed_standby=True,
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
