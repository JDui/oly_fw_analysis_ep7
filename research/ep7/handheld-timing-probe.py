"""Replay the timing seams on the E-P7 without touching a card."""

import argparse
import csv
import json
from pathlib import Path
from runpy import run_path
from struct import pack


rec = run_path(str(Path(__file__).with_name('rec-handheld-probe.py')))
HandheldReplay, require = rec['HandheldReplay'], rec['require']
SP, SHOOTER = rec['SP'], rec['SHOOTER']
CAP, IMAGE_JOB, FILE_JOB = rec['CAP'], rec['JOB'], rec['NEXT_JOB']
KIND, HANDLE = rec['RECORD_KIND'], rec['FRAME_IDS'][-1]


def inspect(candidate, engine):
    report = json.loads((candidate / 'report.json').read_text())
    symbols = json.loads((candidate / 'symbols.json').read_text())
    m = HandheldReplay((candidate / report['image']).read_bytes(), engine)

    def sym(name):
        return int(symbols[name]['address'], 16)

    def helper(name, *args):
        for i, value in enumerate(args[2:]):
            m.word_set(SP + 12 + i * 4, value)
        m.replay(sym('_ep7hr_profile_' + name),
                 registers=dict(zip(('d0', 'd1'), args[:2])))

    def tick(when):
        m.word_set(sym('_ep7hr_clock_ticks'), (start + when) & 0xffffffff)

    def stock_signal():
        m.regs['pc'] = sym('ep7dr_hr_tick_bridge')
        m.ret(0)

    start = 0xffffffd0
    m.shells[0x60031ED1] = stock_signal
    tick(0)
    m.replay(0x60055AA0, mid=True, stop=(0x60055AA7,))
    require(m.word(sym('_ep7hr_clock_ticks')) == start + 1, 'stock tick seam lost its count')
    m.word_set(sym('_ep7hr_press_tick'), start)
    helper('arm', SHOOTER)

    m.add('capture', CAP, bytes(24832))
    m.write(CAP + 23920, pack('<H', 1))
    for name, address in (('image_job', IMAGE_JOB), ('file_job', FILE_JOB)):
        m.add(name, address, bytes(300))
        m.word_set(address + 28, CAP)
        m.word_set(address + 56, HANDLE)
        m.write(address + 280, bytes([KIND]))

    def mark(point, at):
        tick(at)
        helper('mark', point)

    for i, at in enumerate((11, 48, 66, 90)):
        mark(12 + i, at)
    mark(10, 100)
    mark(16, 106)
    mark(17, 110)
    tick(115)
    m.shells[0x602C818C] = lambda: m.ret(0)
    m.word_set(SP + 16, 0x02000100)
    m.replay(0x602C805F, mid=True, stop=(0x602C8064,))
    mark(1, 120)
    mark(2, 130)
    helper('alignment', 0, 13, 9, 8, 9)
    mark(3, 280)
    mark(4, 285)
    mark(5, 1785)
    helper('result', 27, KIND, HANDLE, 11, 3)
    # Foreign capture data cannot claim the selected slot's encoding stamps.
    tick(1790)
    m.word_set(IMAGE_JOB + 56, HANDLE - 1)
    helper('image_begin', IMAGE_JOB, CAP)
    m.word_set(IMAGE_JOB + 56, HANDLE)
    tick(1800)
    helper('image_begin', IMAGE_JOB, CAP)
    tick(2200)
    m.shells[0x603DFA41] = lambda: m.ret(1)
    m.replay(0x603E5F48, mid=True, stop=(0x603E5F4D,), registers=dict(a0=IMAGE_JOB))
    tick(2208)
    m.replay(0x603E4252, mid=True, stop=(0x603E4257,), registers=dict(a2=FILE_JOB))

    captured, closed = [], []
    file_handle = 0x1970f000

    def open_csv():
        name = b'C:\\EP7TIME.CSV\0'
        require(m.read(m.regs['a0'], len(name)) == name and m.read(m.regs['a1'], 2) == b'w\0',
                'diagnostic writer did not use its own file')
        m.regs['a0'] = file_handle
        m.ret(0)

    def write_csv():
        require(m.regs['a1'] == file_handle and m.regs['d1'] == 1, 'diagnostic write used a foreign handle')
        captured.append(m.read(m.regs['a0'], m.regs['d0']).decode('ascii'))
        m.ret(1)

    def close_csv():
        closed.append(m.regs['a0'])
        m.ret(0)

    m.shells.update({0x60634FBC: open_csv, 0x60635041: write_csv, 0x60634FC5: close_csv,
                     0x602C818C: lambda: m.ret(0), 0x603E4B49: lambda: m.ret(0)})

    def half_press():
        m.word_set(SP + 16, 0x02000100)
        m.replay(0x602C805F, mid=True, stop=(0x602C8064,))

    tick(2250)
    half_press()
    require(not captured, 'export contended with the native file job')
    tick(2748)
    m.replay(0x603E427C, mid=True, stop=(0x603E4282,), registers=dict(a2=FILE_JOB))
    tick(2760)
    m.replay(0x60942536, mid=True, stop=(0x6094253B,), registers=dict(a0=SHOOTER))
    tick(6500)
    half_press()
    half_press()
    require(len(captured) == 1 and closed == [file_handle], 'success report was lost or written twice')
    result = next(csv.DictReader(captured[0].splitlines()))
    expected = dict(rec_to_arm_ticks='1', rec_to_raw_ticks='120', registration_ticks='150',
                    reconstruction_ticks='1500', rec_image_ticks='400', file_queue_ticks='8',
                    rec_file_ticks='540', rec_to_file_done_ticks='2748',
                    rec_to_shoot_idle_ticks='100', rec_to_record_done_ticks='2760',
                    rec_to_ready_boundary_ticks='2760', used_frame_mask='11', worker_cpus='3',
                    native_file_status='0', body_status_code='27', matched_2='9', phase_2='8',
                    rec_to_take1_ticks='11', rec_to_take4_ticks='90', local_2='9',
                    rec_to_first_record_job_ticks='106', rec_to_group_ready_ticks='110',
                    group_to_raw_ticks='10', rec_to_early_half_press_ticks='115')
    require(all(result[name] == value for name, value in expected.items()), 'CSV stage timing or ownership differs')

    m.word_set(sym('_ep7hr_press_tick'), (start + 6500) & 0xffffffff)
    helper('arm', SHOOTER)
    mark(2, 6600)
    mark(3, 6700)
    helper('result', 17, KIND, HANDLE, 0, 0)
    half_press()
    failure = next(csv.DictReader(captured[-1].splitlines()))
    require(len(captured) == 2 and failure['body_status_code'] == '17' and
            failure['registration_ticks'] == '100' and all(not failure[name] for name in
                ('reconstruction_ticks', 'rec_image_ticks', 'rec_file_ticks', 'rec_to_ready_boundary_ticks')),
            'a rejected burst fabricated missing timing or did not export')
    return dict(status='passed', hash_checks_performed=False, hardware_executed=False,
                native_tick_and_file_hooks=True, tick_wrap=True, no_card_write_during_record=True,
                missing_stages_blank=True, example_counts_are_fixture_inputs=True,
                success=result, rejected=failure)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('candidate', 'engine', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    args.out.write_text(json.dumps(inspect(args.candidate, args.engine), indent=2) + '\n')
