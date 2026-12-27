"""Compare one AF target across the neural, previous and current searches."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import tempfile

import numpy as np

from samples import samples
from search_replay import Replay, overlaps, translate, wider


def geometry(data):
    """Coordinates in the supplied CUHK crop, not the square cascade window."""
    ratios = []
    for _, box, eyes in samples(data, 'fit'):
        dx, dy = eyes[1] - eyes[0]
        if dx <= 0:
            raise ValueError('Expected ordered eye labels')
        mx, my = (eyes.mean(axis=0)-box[:2])/box[2]
        ratios.append((dx/box[2], mx, my, abs(dy/dx)))
    values = np.percentile(ratios, [5, 50, 95], axis=0).round(5)
    return dict(faces=len(ratios), percentiles=[5, 50, 95], spacing=values[:, 0].tolist(),
                offset_x=values[:, 1].tolist(), offset_y=values[:, 2].tolist(),
                absolute_slope=values[:, 3].tolist())


def groups(frame, rects, index):
    w, h = (rects[:, 1]-rects[:, 0]).T
    valid = (w >= 8) & (h >= 8)
    if not valid.any():
        return
    yield 'all', valid
    yield 'development' if index % 3 == 0 else 'remaining', valid
    largest = w[valid].max()
    for low, high in [(8, 16), (16, 24), (24, 32), (32, 48), (48, 96), (96, 129), (129, np.inf)]:
        key = f'{low}_{high}' if high != np.inf else '129_plus'
        if low <= largest < high:
            # Disjoint scene bins. A hit on any valid face in the scene counts.
            yield 'largest_' + key, valid
        target = valid & (w >= low) & (w < high)
        if target.any():
            # A crowded scene can contribute to several target bins.
            yield 'target_' + key, target
    if frame.mean() < 68:
        return
    dark = np.zeros(len(w), bool)
    for i in np.flatnonzero(valid & (w <= 128)):
        a, b = rects[i]
        x, y = np.floor((2*a+b)/3).astype(int)
        xx, yy = np.ceil((a+2*b)/3).astype(int)
        dark[i] = frame[y:yy, x:xx].mean() < 68
    for key, target in [('shaded_8_24', dark & (w < 24)), ('shaded_24_to_128', dark & (w >= 24))]:
        if target.any():
            yield key, target


def move_small(replay, frame, labels, counts):
    """Score the originally matched label(s) only. Move toward frame centre."""
    direction = np.where(labels.mean(axis=(0, 1)) < [192, 128], 1, -1)
    counts['starts'] += 1
    for step in range(1, 17):
        offset = min(step, 16-step) * direction * [3, 2]
        mask, box, _, stats = replay.predict(translate(frame, *offset), 2)
        counts['steps'] += 1
        counts[['scan', 'track', 'verify'][stats[0]]] += 1
        if mask >= 0:
            counts['original_iou50'] += int(overlaps(box, labels+offset).any())
            if box[2] < 20 and mask:
                raise AssertionError('Small face emitted eyes')


def compare(old, new, rows):
    report = defaultdict(Counter)
    motion = Counter()
    for i, (frame, rects) in enumerate(rows):
        subsets = dict(groups(frame, rects, i))
        if not subsets:
            continue
        results = {'neural': new.predict(frame, 0), 'previous': old.predict(frame), 'current': new.predict(frame)}
        matches = {}
        for source, (mask, box, _, _) in results.items():
            matches[source] = overlaps(box, rects) & subsets['all'] & (mask >= 0)
        for key, eligible in subsets.items():
            row = report[key]
            row['frames'] += 1
            hits = {}
            for name, matched in matches.items():
                hits[name] = bool((matched & eligible).any())
                row[name] += int(hits[name])
                if key.startswith('shaded_') and not hits[name]:
                    kind = 'other_face' if matched.any() else 'no_box' if results[name][0] < 0 else 'unmatched'
                    row[name + '_' + kind] += 1
            row['gained'] += int(hits['current'] and not hits['previous'])
            row['lost'] += int(hits['previous'] and not hits['current'])
            row['neural_only_vs_current'] += int(hits['neural'] and not hits['current'])
            row['current_only_vs_neural'] += int(hits['current'] and not hits['neural'])
        mask, box, _, _ = results['current']
        if mask >= 0 and box[2] < 20:
            if mask:
                raise AssertionError('Small face emitted eyes')
            if matches['current'].any():
                move_small(new, frame, rects[matches['current']], motion)
    return dict(groups=report, small_motion=motion)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for param in ('upstream', 'previous', 'model', 'cascade', 'data', 'wider', 'labels'):
        parser.add_argument(param, type=Path)
    args = parser.parse_args()
    if not (args.model / 'pair_weights.h').is_file():
        parser.error('Use the same fitted pair verifier in both builds')
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder)
        (path / 'old').mkdir()
        prev = Replay(path / 'old', args.upstream, args.cascade, args.model, trial=args.previous)
        current = Replay(path, args.upstream, args.cascade, args.model)
        result = compare(prev, current, wider(args.wider, args.labels))
        result['geometry'] = geometry(args.data)
        print(json.dumps(result, indent=2, sort_keys=True))
