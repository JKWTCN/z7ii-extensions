"""Compare integer C on identical native-face proxy boxes, before temporal validation."""
import argparse
from collections import Counter
import json
from pathlib import Path
import tempfile

import numpy as np

from fit import accurate, candidate, compile_replay
from samples import animals, backgrounds, samples


def measure(stats, lib, table, gate, frame, box, truth=None, covered=False):
    stats['boxes'] += 1
    result = np.zeros((2, 3), np.int32)
    mask = lib.baseline(frame, box, result)
    if mask < 0:
        stats['patch_rejected'] += 1
        return
    stats['eligible'] += 1
    score, fast_xy = candidate(lib, frame, box, table)
    fast_mask = 3 if score >= gate else 0
    stats['skipped_stage2'] += bool(fast_mask)
    for label, used, eyes in [('baseline', mask, result[:, :2]), ('ridge', fast_mask, fast_xy),
                              ('hybrid', fast_mask or mask, fast_xy if fast_mask else result[:, :2])]:
        prefix = label + '_'
        stats[prefix + 'emitted'] += bool(used)
        stats[prefix + 'pairs'] += int(used == 3)
        if truth is not None:
            active = (used & np.array([1, 2])) != 0
            good = accurate(eyes, truth)
            if covered:
                good[0] = False
                stats[prefix + 'covered_side'] += int(active[0])
            stats[prefix + 'any_correct'] += int((active & good).any())
            stats[prefix + 'both_correct'] += int((active & good).all())
            stats[prefix + 'any_wrong'] += int((active & ~good).any())


def compare(args, lib, table, gate):
    results = {k: Counter() for k in ('original', 'quarter', 'jitter', 'taller', 'covered')}
    rng = np.random.default_rng(17)
    for frame, box, truth in samples(args.data, 'test'):
        def probe(name, image=frame, b=box):
            measure(results[name], lib, table, gate, image, b, truth, name == 'covered')

        probe('original')
        probe('quarter', frame // 4)
        w = int(box[2])
        jitter = box.copy()
        jitter[:2] += np.rint(rng.uniform(-.1, .1, 2) * w).astype(np.int32)
        jitter[2:] = np.rint(box[2:] * rng.uniform(.8, 1.2)).clip(16, 128)
        if 0 <= jitter[0] < 384 and 0 <= jitter[1] < 256:
            probe('jitter', b=jitter)
        taller = box.copy()
        taller[1] -= round(w * .13)
        taller[3] = round(w * 1.32)
        if taller[1] >= 0:
            probe('taller', b=taller)
        x, y = np.rint(truth[0]).astype(int)
        r = w // 7
        covered = frame.copy()
        covered[max(0,y-r):y+r, max(0,x-r):x+r] = int(frame.mean())
        probe('covered', covered)
    if not results['original']['boxes']:
        raise ValueError('No test boxes with two eye labels. WIDER val often has only box labels.')
    for name, source, reader in [('coco', args.coco, backgrounds), ('pets', args.pets, animals)]:
        if source:
            results[name] = Counter()
            for image, box, _ in reader(source):
                measure(results[name], lib, table, gate, image, box)
            if not results[name]['boxes']:
                raise ValueError(f'No {name} probes')
    return results


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('data', type=Path)
    p.add_argument('model', type=Path)
    p.add_argument('extensions', type=Path, help='Unmodified upstream v0.45.0 extensions directory')
    p.add_argument('--coco', type=Path)
    p.add_argument('--pets', type=Path)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp, np.load(args.model / 'weights.npz') as weights:
        lib = compile_replay(tmp, args.extensions, True)
        table, gate = weights['table'], int(weights['gate'])
        if table.shape != (49, 16) or table.dtype != np.int8 or not table.flags.c_contiguous or gate <= 0:
            raise ValueError('Invalid model')
        result = compare(args, lib, table, gate)
    print(json.dumps(dict(gate=gate, results=result), indent=2))


if __name__ == '__main__':
    main()
