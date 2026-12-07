#!/usr/bin/env python3
"""Replay the 034 COLOR gradation input through the native 1100 CPU path."""

import argparse
from dataclasses import replace
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from ep7_candidate_startup_sim import BASE, CALLER, SP, STACK, Machine, Region, require, returned


ACTIVE, CAPTURE, LIVE = 0x6250ba00, 0xaf6037c0, 0xa2731098
JOB, COMPACT, HEADER = 0x19800000, 0x19720000, 0x19730000
REQUEST, CONTEXT, OUTPUT = JOB + 11364, 0x19200000, 0x19400000
JOB_GRADATION, COMPACT_GRADATION = 36 + 5524, 2108
HDR_TAGS = (0, 0x445201fe, 0x445202fd)


def inspect(candidate, engine):
    report = json.loads((candidate / 'report.json').read_text())
    require(report.get('area_dynamic_range'), 'expected an Area DR candidate')
    image = (candidate / report['image']).read_bytes()
    machine = Machine(image, engine)
    stack = machine.regions['stack']
    machine.regions['stack'] = replace(stack, data=stack.data + bytes(64))
    guard = machine.regions['stack_after']
    machine.regions['stack_after'] = replace(guard, address=guard.address + 64)
    patches = {row['site']: row for row in report['patches']}
    shoulder = report['area_dynamic_range'].get('color_auto_shoulder', False)
    for site in ('0x603ae830', '0x603537f0', '0x6035390c'):
        require((site in patches) == shoulder, 'RGB job extension and hook must travel together')

    def region(name, base, data, alias=None):
        machine.regions[name] = Region(name, base, data, 'rw', True, alias_of=alias)

    def word(name, offset, value):
        machine.mutate(name, offset, struct.pack('<I', value))

    def select(level):
        word('active', 4 * (1769 + 963), HDR_TAGS[level])
        machine.regions['active_alias'] = replace(machine.regions['active_alias'],
                                                   data=machine.regions['active'].data)

    def native(start, end, **registers):
        result = machine.run(start, end, overrides=registers, limit=10000, full_trace=True)
        returned(result, end)
        require(result['registers']['sp'] == SP, 'native caller stack changed')
        return result

    def call(target, mask, frame, **registers):
        code = b'\xdd' + struct.pack('<i', target - CALLER) + bytes([mask, frame])
        machine.regions['caller'] = Region('caller', CALLER, code, 'rx')
        return native(CALLER, CALLER + 7, **registers)

    def native_rgb():
        native(0x60354efb, 0x60354f03, a2=REQUEST, a3=JOB + 36)
        require(machine.read(REQUEST + 1797, 1) == machine.read(JOB + JOB_GRADATION, 1),
                'native builder lost the gradation parameter')
        machine.mutate('output', 0, bytes(8192))
        call(0x603ae80d, 0xf0, 16, a0=CONTEXT)
        pointers = struct.unpack('<3I', machine.read(OUTPUT + 2596, 12))
        require(len(set(pointers)) == 1, 'native RGB tuple differs by channel')
        return pointers[0]

    active = machine.read(0x600b90cc, 3560 * 4)
    region('active', ACTIVE, active)
    region('active_alias', ACTIVE + 0x40000000, active, 'active')
    region('settings', 0x62253594, struct.pack('<I', ACTIVE))
    region('readonly_root', 0xa2711a88, struct.pack('<I', 0x60078e2c))
    region('ring', 0xa2715c8c, bytes(4))
    region('busy_flag', 0x62257b04, bytes(1))
    region('busy_context', 0x61fa7538, bytes(4))
    region('native_diagnostic_flags', 0xa272e4a8, bytes(32))
    region('capture', CAPTURE, bytes(41984))
    region('live', LIVE, bytes(5 * 980))
    region('job', JOB, bytes(15516 if shoulder else 15512))
    region('compact', COMPACT, bytes(3096))
    region('header', HEADER, struct.pack('<2I', JOB, COMPACT))
    region('context', CONTEXT, bytes(200))
    region('output', OUTPUT, bytes(8192))
    helpers = machine.read(0x6143ca00, 6144)
    machine.regions['native_early_helpers'] = Region('native_early_helpers', 0x47000800, helpers, 'rx')
    machine.mutate('job', 11364 + 10, struct.pack('<3H', 11, 0x100d, 2))
    machine.mutate('job', 11364 + 28, struct.pack('<H', 0x0105))
    machine.mutate('context', 4, struct.pack('<3I', REQUEST, 0, OUTPUT))
    word('context', 52, 11)
    word('context', 60, 2)

    capture_observer = int(next(row['site'] for row in patches.values()
                                if row.get('target') == 'ep7dr_capture_sample_bridge'), 16)
    live_observer = int(next(row['site'] for row in patches.values()
                             if row.get('target') == 'ep7dr_live_sample_bridge'), 16)
    machine.mutate('capture', 24053, b'\x0b')
    machine.mutate('capture', 24083, b'\x01')
    machine.mutate('live', 941, b'\x0b')
    machine.mutate('live', 944, b'\x01')
    word('stack', SP - STACK + 4, COMPACT)
    word('stack', SP - STACK + 8, LIVE)
    word('stack', SP - STACK + 16, JOB)
    word('stack', SP - STACK + 20, CAPTURE)

    if shoulder:
        word('job', 11364, 0x60355fd4)
        word('job', 11368, JOB + 14576)
        word('job', 14576, JOB)
        word('job', 14584, REQUEST)

    results = []
    for level in (0, 1, 2):
        select(level)
        machine.mutate('capture', 24018, bytes(2))  # Native capture population on each shot.
        machine.mutate('compact', COMPACT_GRADATION, b'\x00')
        capture_before = machine.regions['capture'].data
        expected = 2 if level else 0
        native(capture_observer, capture_observer + 7, d0=CAPTURE)
        require(machine.regions['capture'].data ==
                capture_before[:24018] + bytes([expected]) + capture_before[24019:],
                'capture sample changed fields outside native gradation')
        native(live_observer, live_observer + 7, d0=LIVE)
        select(0)  # Later edits may not replace the in-flight decisions.
        native(0x603e65a7, 0x603e65bf, d3=JOB + 36)
        native(0x603e669f, 0x603e66a5, d3=JOB + 36)
        require(machine.read(JOB + JOB_GRADATION, 1) == bytes([expected]),
                'capture converter did not take the frozen gradation')
        if shoulder:
            capture_job = int(next(row['site'] for row in patches.values()
                                   if row.get('target') == 'ep7dr_capture_to_job_bridge'), 16)
            word('job', 4, 0x603e7b83)
            native(capture_job, capture_job + 7, d0=CAPTURE, d1=JOB + 36)
        still_lut = native_rgb()
        if shoulder:
            word('job', 4, 0x60306ad5)
            word('job', 15512, 0)
        native(0x603119bb, 0x603119c2, a0=HEADER, d0=0, d1=0)
        require(machine.read(JOB + JOB_GRADATION, 1) == bytes([expected]),
                'live converter did not take the frozen gradation')
        preview_lut = native_rgb()
        require(preview_lut == still_lut, 'capture and live selected different gradation curves')
        results.append(dict(saved_level=level, native_gradation=expected, rgb_lut=hex(still_lut)))
    require(results[0]['rgb_lut'] == '0x604ede78' and
            results[1]['rgb_lut'] == results[2]['rgb_lut'], 'Normal and AUTO routing differs')
    auto = int(results[1]['rgb_lut'], 16)
    if shoulder:
        stock_curve = struct.unpack('<256H', machine.read(0x604ee278, 512))
        curve = struct.unpack('<256H', machine.read(auto, 512))
        require(curve[:55] == stock_curve[:55] and stock_curve.index(4095) == 237 and
                curve.index(4095) == 255 and all(a < b for a, b in zip(curve, curve[1:])),
                'AUTO did not retain the full highlight ramp')
    else:
        require(auto == 0x604ee278, 'stock AUTO LUT differs')

    select(2)
    machine.mutate('capture', 24018, b'\x01\x00')
    native(capture_observer, capture_observer + 7, d0=CAPTURE)
    require(machine.read(CAPTURE + 24018, 2) == b'\x01\x00', 'native gradation was overwritten')
    machine.mutate('capture', 24018, bytes(2))
    machine.mutate('capture', 24134, b'\x01')
    native(capture_observer, capture_observer + 7, d0=CAPTURE)
    require(machine.read(CAPTURE + 24018, 2) == bytes(2), 'special capture was modified')
    machine.mutate('live', 941, b'\x02')  # Reuse the COLOR owner for a different picture mode.
    native(live_observer, live_observer + 7, d0=LIVE)
    machine.mutate('compact', COMPACT_GRADATION, b'\x00')
    native(0x603119bb, 0x603119c2, a0=HEADER, d0=0, d1=0)
    require(machine.read(JOB + JOB_GRADATION, 1) == b'\x00', 'an unrelated mode retained AUTO')
    return dict(status='passed', grade_selection=results, originals_preserved=True,
                hardware_executed=False, hash_checks_performed=False)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--candidate', type=Path, required=True)
    parser.add_argument('--engine', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    result = inspect(args.candidate, args.engine)
    args.out.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result))
