"""Measure handheld registration and reconstruction on a noise-free optical chart.

Build stack.c as a host shared library, then run this script with its path.
NumPy supplies the continuous scene and the independent reference samples.
"""
import argparse
import ctypes as ct
from pathlib import Path

import numpy as np


class Geometry(ct.Structure):
    _fields_ = [(name, ct.c_uint) for name in ('width', 'height', 'left', 'top', 'right', 'bottom')]


class Frame(ct.Structure):
    _fields_ = [('raw', ct.c_void_p), ('x_q4', ct.c_int), ('y_q4', ct.c_int), ('roll_q14', ct.c_int)]


class Stack(ct.Structure):
    _fields_ = [('count', ct.c_uint), ('frames', Frame * 3)]


WIDTH, HEIGHT = 1000, 800
Y, X = np.mgrid[:HEIGHT, :WIDTH]
SHIFTS = [(0, 0), (1.5, -1.25), (-1.75, .75)]
BANDS = (.08, .10, .12, .14, .16, .18, .20, .22)


def observation(dx, dy, ideal=False):
    x, y = X - dx, Y - dy
    image = np.full(X.shape, 1700.)
    rng = np.random.default_rng(241)
    frequencies = rng.uniform(-.065, .065, (14, 2))
    for (fx, fy), phase in zip(frequencies, rng.uniform(0, 2 * np.pi, len(frequencies))):
        image += 32 * np.sin(2 * np.pi * (fx * x + fy * y) + phase)
    for band, frequency in enumerate(BANDS):
        area = (x >= 125 * band) & (x < 125 * (band + 1)) & (y > 12) & (y < 138)
        # Unit pixel aperture and a Gaussian optical PSF with sigma 0.72 pixels.
        response = 1 if ideal else np.sinc(frequency) * np.exp(-2 * np.pi**2 * (.72 * frequency)**2)
        image[area] = 1700 + 65 * response * np.sin(2 * np.pi * frequency * x[area] + .35)
    cfa = np.array([[90, 210], [215, 310]])[Y % 2, X % 2]
    return np.rint(image + cfa).astype(np.uint16)


def pack(raw):
    pair = raw.reshape(HEIGHT, WIDTH // 10, 5, 2)
    out = np.zeros((HEIGHT, WIDTH // 10, 16), dtype=np.uint8)
    out[:, :, 0:15:3] = pair[:, :, :, 0]
    out[:, :, 1:15:3] = (pair[:, :, :, 0] >> 8) | (pair[:, :, :, 1] << 4)
    out[:, :, 2:15:3] = pair[:, :, :, 1] >> 4
    return out


def reconstruct(path, images, same_phase=False):
    lib = ct.CDLL(str(path.resolve()))
    lib.ep7_handheld_prepare.argtypes = [ct.POINTER(Geometry), ct.POINTER(ct.c_void_p), ct.c_uint,
                                         ct.c_void_p, ct.POINTER(Stack), ct.c_void_p]
    lib.ep7_handheld_merge_rows.argtypes = [ct.POINTER(Geometry), ct.POINTER(Stack), ct.c_void_p,
                                            ct.c_uint, ct.c_uint, ct.c_uint]
    g, stack = Geometry(WIDTH, HEIGHT, 4, 4, WIDTH - 4, HEIGHT - 4), Stack()
    pointers = (ct.c_void_p * len(images))(*(im.ctypes.data for im in images))
    scratch = ct.create_string_buffer(8192)
    count = lib.ep7_handheld_prepare(ct.byref(g), pointers, len(images), scratch, ct.byref(stack), None)
    if same_phase:
        assert count == 1, 'identical sampling positions were accepted for super-resolution'
        return
    assert count == len(images)
    shifts = [(f.x_q4 / 4, f.y_q4 / 4) for f in stack.frames]
    assert shifts == SHIFTS, shifts
    out = np.zeros_like(images[0])
    assert lib.ep7_handheld_merge_rows(ct.byref(g), ct.byref(stack), out.ctypes.data, 0, HEIGHT, 22)
    # The last physical slot is both a measured input and the stock save's
    # destination. Exercise both traversal directions with real source data.
    lib.ep7_handheld_render_rows.argtypes = lib.ep7_handheld_merge_rows.argtypes
    for index in (1, 2):
        dest = images[index].copy()
        stack.frames[index].raw = dest.ctypes.data
        strip = np.empty_like(dest[:4])
        rows = range(0, HEIGHT, 4) if stack.frames[index].y_q4 >= 0 else range(HEIGHT - 4, -1, -4)
        for first in rows:
            assert lib.ep7_handheld_render_rows(ct.byref(g), ct.byref(stack), strip.ctypes.data,
                                                first, first + 4, 22)
            dest[first:first + 4] = strip
        np.testing.assert_array_equal(dest, out)
        stack.frames[index].raw = images[index].ctypes.data
    data = out.astype(np.uint16)
    mid = data[:, :, 1:15:3]
    return np.stack((data[:, :, 0:15:3] + ((mid & 15) << 8),
                     (mid >> 4) + (data[:, :, 2:15:3] << 4)), axis=-1).reshape(X.shape)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    args = parser.parse_args()
    source = observation(0, 0)
    images = [pack(observation(dx, dy)) for dx, dy in SHIFTS]
    result = reconstruct(args.library, images)
    reconstruct(args.library, [images[0].copy() for _ in images], same_phase=True)
    truth = observation(0, 0, ideal=True).astype(float)
    region = (Y >= 28) & (Y < 124) & (X % 125 > 8) & (X % 125 < 116)
    single, fused = [np.sqrt(np.mean((im[region] - truth[region])**2)) for im in (source, result)]
    assert fused < .85 * single, (single, fused)
    print(f'Three known sampling phases recovered. Grating RMSE in RAW codes: {single:.2f} to {fused:.2f}.')
