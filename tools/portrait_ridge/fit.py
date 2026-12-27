"""Fit a local binary pattern eye template by ridge regression. No neural features."""
import argparse
import ctypes as ct
from itertools import islice
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from samples import samples

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
FRAME = np.ctypeslib.ndpointer(np.uint8, shape=(256, 384), flags='C_CONTIGUOUS')
BOX = np.ctypeslib.ndpointer(np.int32, shape=(4,), flags='C_CONTIGUOUS')
GRIDS = np.ctypeslib.ndpointer(np.uint8, shape=(2, 25, 23), flags='C_CONTIGUOUS, WRITEABLE')
TABLE = np.ctypeslib.ndpointer(np.int8, shape=(49, 16), flags='C_CONTIGUOUS')
EYES = np.ctypeslib.ndpointer(np.int32, shape=(2, 3), flags='C_CONTIGUOUS, WRITEABLE')


def compile_replay(build, sdk=ROOT / 'extensions', reference=False, *, cascade=None, pairs=None,
                   trial=ROOT / 'extensions', fallback=False):
    output = Path(build) / 'ridge.so'
    flags = ['-I', sdk / 'sdk/core', '-I', trial / 'plugins/people_af']
    if cascade is not None:
        import sys
        sys.path.insert(0, str(ROOT))
        from extensions.tools.people_cascade import write_header
        write_header(cascade, Path(build) / 'face_cascade.h')
        flags.append('-DTEST_SEARCH')
        if pairs is not None:
            flags.extend(['-DZ72_PEOPLE_PAIR', '-I', pairs.parent])
    if reference:
        people = sdk / 'plugins/people_af'
        source = (people / 'people.c').read_text()
        end = 'static int find_person('
        if 'static void portrait_curve(' in source:
            flags.append('-DREFERENCE_CROP')
            end = 'static int claim_local('
        # Keep the exact raw patch and low-light logic, without linking the RTOS worker.
        (Path(build) / 'preprocess.h').write_text(
            source[source.index('static int patch('):source.index('static int same_patch(')] +
            source[source.index('static unsigned portrait_scene_mean('):source.index(end)])
        flags = ['-I', people, *flags, '-DREFERENCE', '-Wno-unused-function', '-I', build]
        if fallback:
            flags = ['-DZ72_PEOPLE_SEARCH', '-I', trial / 'plugins/people_af', *flags]
    subprocess.run(['clang', '-shared', '-fPIC', '-O3', '-Wall', '-Wextra', '-Werror',
                    '-std=c11', *flags, HERE / 'replay.c', '-o', output], check=True)
    lib = ct.CDLL(str(output.resolve()))
    lib.encode.argtypes = [FRAME, BOX, GRIDS]
    lib.encode_pair.argtypes = [FRAME, BOX, np.ctypeslib.ndpointer(
        np.uint8, shape=(17, 29), flags='C_CONTIGUOUS, WRITEABLE')]
    lib.locate_pair.argtypes = [FRAME, BOX, TABLE, EYES]
    if reference:
        lib.baseline.argtypes = [FRAME, BOX, EYES]
    if cascade is not None:
        lib.fullframe.argtypes = [FRAME, BOX, EYES, TABLE, ct.c_int, ct.c_int, BOX, BOX]
    return lib


def features(data, lib):
    rng = np.random.default_rng(72)
    grids = np.empty((2, 25, 23), np.uint8)
    for frame, box, truth in data:
        cx, cy, w, _ = map(int, box)
        if not lib.encode(frame, box, grids):
            continue
        # Mix random candidates and local offsets. The right eye is reflected.
        peaks = (truth - [cx, cy]) * (32/w) * [[1, 1], [-1, 1]] + 12
        coords = rng.integers([11, 13], size=(2, 16, 2))
        coords[:, :6] = np.rint(peaks[:, None, :] + rng.normal(0, 1.3, (2, 6, 2))).clip(0, [10, 12])
        d2 = ((coords - peaks[:, None, :])**2).sum(axis=2)
        target = np.exp(-d2 / 4)
        x, y = coords.transpose(2, 0, 1)
        taps = 2*np.arange(7)
        code = grids[np.arange(2)[:, None, None, None],
                     y[:, :, None, None] + taps[:, None], x[:, :, None, None] + taps]
        yield code.reshape(-1, 49), target.ravel()


def solve(data):
    # Accumulate normal equations in batches to bound memory on larger datasets.
    gram = np.zeros((784, 784))
    rhs = np.zeros(784)
    count = 0
    while batch := list(islice(data, 256)):
        codes, targets = zip(*batch)
        x = np.eye(16, dtype=np.float32)[np.concatenate(codes)].reshape(-1, 784)
        gram += x.T @ x
        rhs += x.T @ np.concatenate(targets).astype(np.float32)
        count += len(batch)
    if not count:
        raise ValueError('No suitable face boxes with two eye labels')
    coef = np.linalg.solve(gram + count * .03 * np.eye(784), rhs)
    if not np.isfinite(coef).all() or not coef.any():
        raise ValueError('No finite nonzero model could be fitted')
    table = np.rint(coef * (127 / np.abs(coef).max())).astype(np.int8).reshape(49, 16)
    print(f'Fitted {table.size} bytes on {count} faces')
    return table


def candidate(lib, frame, box, table):
    out = np.zeros((2, 3), np.int32)
    score = lib.locate_pair(frame, box, table, out)
    return score, out[:, :2]


def accurate(eyes, truth):
    # Same 20% of interocular distance as tools/portrait_af/train_eyes.py.
    return np.linalg.norm(eyes-truth, axis=1) <= .2 * np.linalg.norm(truth[0]-truth[1])


def calibrate(data, lib, table):
    rows = []
    for frame, box, truth in data:
        for image in (frame, frame // 4):
            score, eyes = candidate(lib, image, box, table)
            rows.append((score, accurate(eyes, truth).all()))
    if not rows:
        raise ValueError('No calibration samples')
    scores, good = np.asarray(sorted(rows, reverse=True)).T
    accepted = np.arange(1, 1 + len(scores))
    wrong = np.cumsum(1 - good)
    # Accept as many as possible at <= 0.5% calibration errors. Include tied scores.
    valid = (scores > 0) & (scores != np.r_[scores[1:], -32768]) & (wrong * 200 <= accepted)
    if not valid.any():
        raise ValueError('No gate met the calibration error target')
    index = np.nonzero(valid)[0][-1]
    print(f'Calibration {accepted[index]}/{len(rows)} accepted, {wrong[index]} wrong pairs')
    return int(scores[index])


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('data', type=Path)
    p.add_argument('output', type=Path)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as build:
        lib = compile_replay(build)
        table = solve(features(samples(args.data, 'fit'), lib))
        gate = calibrate(samples(args.data, 'cal'), lib, table)
    args.output.mkdir(parents=True, exist_ok=True)
    np.savez(args.output / 'weights.npz', table=table, gate=gate)
    rows = ''.join('    {' + ', '.join(map(str, row)) + '},\n' for row in table)
    (args.output / 'ridge_weights.h').write_text(
        f'/* Generated by fit.py. For research use. */\nenum {{ RIDGE_GATE = {gate} }};\n'
        'static const int8_t ridge_weights[RIDGE_CELLS][16] = {\n' + rows + '};\n', encoding='ascii')


if __name__ == '__main__':
    main()
