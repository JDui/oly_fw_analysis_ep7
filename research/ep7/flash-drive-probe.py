#!/usr/bin/env python3
"""Replay the native flash refresh and drive projection with modeled property banks."""

import argparse
from importlib import import_module
import json
from pathlib import Path
from struct import pack, unpack

replay = import_module('rec-hdr-probe')
from ep7_flash_drive_patch import DRIVE_RULES, SILENT_DRIVES


DRIVE = 3281
FLASH_DRIVE_REFRESH, FLASH_DRIVE_RETURN = 0x602B4359, 0x602B4366
DRIVE_DESCRIPTOR = 0x604CC98C
DRIVE_CALLBACKS = 0x6043198C
DRIVE_PROPERTIES = 0x60430426
SETTINGS_GET = 0x602AFA81


class DriveReplay(replay.Replay):
    def __init__(self, image, engine):
        super().__init__(image, engine)
        self.effective = {24: 3}  # P mode.
        self.selected = {}
        self.flash_up = False
        del self.shells[SETTINGS_GET]
        del self.regions['validator_buckets']
        self.shells.update({
            0x602CBC0A: lambda: self.ret(self.effective.get(self.regs['d0'], 0)),
            0x602CC0FC: lambda: self.ret(self.selected.get(self.regs['d0'], 0)),
            0x602CBC5D: self.write_effective,
            0x602EF7D8: lambda: self.ret(int(self.flash_up)),
            0x602E956C: lambda: self.ret(0),  # No external flash.
            0x602ED31F: lambda: self.ret(0),
            0x602E95AC: lambda: self.ret(0),
            0x602EE8EB: lambda: self.ret(0),
            0x602D9294: lambda: self.ret(0),  # Art-filter criteria are inactive.
            0x602B669C: lambda: self.ret(0),  # External input criteria are inactive.
            0x602B66B0: lambda: self.ret(0),
            0x602F3F17: lambda: self.ret(0),  # No downstream mode dependencies.
            0x602CA093: lambda: self.ret(0),
            0x602BDD0A: lambda: self.ret(0),  # Drive change notification.
            0x602ED2EC: lambda: self.ret(0),
            0x4700115E: self.fill,
        })
        self.add('option_buckets', 0x62248528, bytes(512))
        self.word_set(0x62248528 + 4 * (DRIVE % 128), 0x62248728)
        self.add('option_entries', 0x62248728,
                 pack('<4I', DRIVE_DESCRIPTOR, 0x62248730, DRIVE_DESCRIPTOR + 20, 0))
        self.add('callback_buckets', 0x62245F48, bytes(256))
        self.add('drive_callback', 0x62246048, pack('<2I', DRIVE_CALLBACKS, 0))
        self.word_set(0x62245F48 + 4 * (DRIVE % 64), 0x62246048)
        self.add('rule_depth', 0x62246E0C, bytes(2))
        self.add('rule_buckets', 0x62246E10, bytes(128))
        self.add('drive_rule', 0x62246E90, pack('<2I', DRIVE_RULES, 0))
        self.word_set(0x62246E10 + 4 * (DRIVE % 32), 0x62246E90)
        self.add('drive_scratch', 0x62245A44, bytes(20 * 64 + 1))
        self.add('setting_observers', 0x61F9EC18, bytes(8))
        self.add('remote_release', 0x622457FC, bytes(2))
        self.add('settings_flags', 0x62248510, bytes(12))

    def write_effective(self):
        self.effective[self.regs['d0']] = self.regs['d1']
        self.ret(0)

    def fill(self):
        self.write(self.word(self.regs['sp'] + 12),
                   bytes([self.regs['d0']]) * self.regs['d1'])
        self.ret(0)

    def tuple_for_drive(self, drive):
        _, _, rows, codes, size, stride = unpack('<HHIIHH', self.read(DRIVE_DESCRIPTOR, 16))
        count = size // stride
        drives = unpack(f'<{count}I', self.read(codes, 4 * count))
        props = unpack('<10H', self.read(DRIVE_PROPERTIES, 20))
        values = unpack('<10I', self.read(rows + stride * drives.index(drive), 40))
        return dict(zip(props, values))

    def transition(self, flash_up, drive):
        self.flash_up = flash_up
        self.replay(FLASH_DRIVE_REFRESH, mid=True, stop=(FLASH_DRIVE_RETURN,), service_limit=400)
        expected = self.tuple_for_drive(drive)
        actual = {sid: self.effective[sid] for sid in expected}
        require = replay.require
        require(self.regs['sp'] == replay.SP and actual == expected,
                f'flash_up={flash_up}: expected drive {drive}, got {actual}')
        require(self.native_value(SETTINGS_GET, DRIVE, mask=0, frame=4) == drive,
                f'public drive readback differs for {drive}')
        return dict(drive=drive, first_curtain=actual[166],
                    electronic_shutter=actual[764], continuous=actual[1487])


def inspect(candidate, engine):
    report = json.loads((candidate / 'report.json').read_text(encoding='utf-8'))
    replay.require('flash_drive' in report, 'candidate does not enable flash-linked drive')
    machine = DriveReplay((candidate / report['image']).read_bytes(), engine)
    cases = []
    for drive in (30, 31, 32, 1):
        machine.selected = machine.tuple_for_drive(drive)
        machine.effective.update(machine.selected)
        # Leave the native silent/anti-shock options enabled in P mode.
        machine.effective[15206] = 0
        opened = machine.transition(True, 12 if drive in SILENT_DRIVES else drive)
        restored = machine.transition(False, drive)
        cases.append(dict(selected=drive, flash_up=opened, flash_down=restored))
    return dict(status='passed', cases=cases, hash_checks_performed=False,
                hardware_executed=False, scope=__doc__)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ('candidate', 'engine', 'out'):
        parser.add_argument(f'--{argument}', type=Path, required=True)
    args = parser.parse_args()
    result = inspect(args.candidate, args.engine)
    args.out.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(f"Passed {len(result['cases'])} built-in flash open/close cases.")
