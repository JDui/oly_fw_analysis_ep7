"""Compare E-P7 target CPU reconstruction on identical packed Bayer strips."""
import argparse
import json
from pathlib import Path
from struct import pack
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from ep7_candidate_startup_sim import CALLER, SP, STACK, Machine, Region, require

WIDTH, HEIGHT, STRIDE, ROW, ROWS = 5200, 3904, 8320, 768, 4
JOB, OUTPUT, SCRATCH = 0x19300000, 0x19310000, 0x19320000
FRAMES = (0x70000000, 0x71efa000, 0x73df4000)

def frame_rows(dx, dy, center=ROW):
    # Known translations on a Bayer mosaic, with smooth variation, cropped
    # texture and a bright patch that exercises the motion/clipping gate.
    data = bytearray()
    for y in range(center - 12, center + 12):
        row = bytearray()
        for x in range(0, WIDTH, 10):
            for j in range(0, 10, 2):
                def sample(p):
                    sx, sy = 4*p-dx, 4*y-dy
                    if dx and 430 <= p <= 490:
                        return 4095
                    return (500 + ((sx // 9) % 123) + ((sy // 5) % 97) +
                            ((p & 1) + 2*(y & 1))*100 + ((sx + sy) & 127))
                a, b = sample(x + j), sample(x + j + 1)
                row.extend((a & 255, (a >> 8) | ((b << 4) & 255), b >> 4))
            row.append((x // 10 + y) & 255)
        data.extend(row)
    return data


def run(directory, engine, frames, shifts, center=ROW, tele=False):
    report = json.loads((directory / 'report.json').read_text())
    symbols = json.loads((directory / 'symbols.json').read_text())
    entry = symbols.get('_ep7_handheld_render_rows_scratch', symbols['_ep7_handheld_render_rows'])
    if tele:
        entry = symbols['_ep7_handheld_tele_rows']
    target = int(entry['address'], 16)
    m = Machine((directory / report['image']).read_bytes(), engine)
    rotation_field = 'registration_fields' in report['rec_handheld']
    m.regions['geometry_stack'] = Region('geometry_stack', JOB,
        pack('<6I I', WIDTH, HEIGHT, 16, 16, 5184, 3888, 3) +
        b''.join(pack('<Iii', address, dx, dy) + (bytes(4) if rotation_field else b'')
                 for address, (dx, dy) in zip(FRAMES, shifts)))
    for index, (address, data) in enumerate(zip(FRAMES, frames)):
        name = f'frame_{index}'
        m.regions[name] = Region(name, address + (center - 12) * STRIDE, bytes(data))
    pitch = 4160 if tele else STRIDE
    m.regions['out'] = Region('out', OUTPUT, bytes(pitch * ROWS), 'rw', True)
    m.regions['tile_scratch'] = Region('tile_scratch', SCRATCH, bytes(16384 if tele else 4096), 'rw')
    # The 2 KiB stack matches the native cross-core call task.
    sp = SP - 32
    if tele:
        require(980 <= center <= 2920, 'tele strip outside crop')
        regs = dict(sp=sp, d0=JOB+24, d1=OUTPUT)
        args = pack('<2I', center - 980, SCRATCH)
    else:
        regs = dict(sp=sp, d0=JOB, d1=JOB+24)
        args = pack('<5I', OUTPUT, center, center + ROWS, 22, SCRATCH)
    m.mutate('stack', sp - STACK + 12, args)
    m.regions['caller'] = Region('caller', CALLER, b'\xdd' + pack('<i', target - CALLER) + bytes(2), 'rx')
    result = m.run(CALLER, CALLER + 7, overrides=regs, limit=6000000)
    require(result['status'] == 'returned' and result['registers']['pc'] == CALLER + 7,
            f'target renderer did not return ({result["fault"]})')
    require(result['registers']['d0'] == 1 and result['registers']['sp'] == sp, 'target renderer rejected the strip')
    return report['release'], result['completed'], m.regions['out'].data


def inspect(baseline, candidate, engine):
    shifts = ((0, 0), (6, -5), (-7, 3))
    frames = [frame_rows(dx, dy) for dx, dy in shifts]
    before, original, expected = run(baseline, engine, frames, shifts)
    after, revised, output = run(candidate, engine, frames, shifts)
    require(output == expected, 'candidate altered the reconstructed Bayer strip')
    evidence = {}
    if 'teleconverter' in json.loads((candidate / 'report.json').read_text()):
        center = 1952
        inputs = [frame_rows(dx, dy, center) for dx, dy in shifts]
        _, full, native = run(candidate, engine, inputs, shifts, center)
        _, cropped, zoomed = run(candidate, engine, inputs, shifts, center, tele=True)
        require(len(zoomed) == 4160 * ROWS, 'tele renderer must return compact rows')
        for j in range(ROWS):
            start = j*STRIDE + 2080
            reference = inputs[0][12*STRIDE+start:12*STRIDE+start+4160]
            row = zoomed[j*4160:(j+1)*4160]
            require(row[:16] == reference[:16] and row[-16:] == reference[-16:] and
                    row[15::16] == reference[15::16], 'tele lost reference edges or packing')
            require(row[16:-16] == native[start+16:start+4160-16] and row != reference,
                    'tele interior differs from native sampling or lacks fusion')
        evidence['tele_strip'] = dict(first_row=center, rows=ROWS, native_instructions=full,
                                      tele_instructions=cropped, reference_margins_preserved=True,
                                      interior_matches_native_sampling=True, row_bytes=4160, strips=486)
    return dict(status='passed', hash_checks_performed=False, hardware_executed=False, **evidence,
                first_row=ROW, rows=ROWS, bytes_equal=len(output), shifts_quarter_pixels=shifts,
                baseline=before, baseline_instructions=original, candidate=after,
                candidate_instructions=revised, speedup=original/revised)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('baseline', 'candidate', 'engine', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    status = inspect(args.baseline, args.candidate, args.engine)
    args.out.write_text(json.dumps(status, indent=2) + '\n')
    print(json.dumps(status))
