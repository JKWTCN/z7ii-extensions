"""Compare independent modes on identical faces and count individual gains and losses."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import tempfile

import numpy as np

from fit import accurate
from search_replay import Replay, portraits


def outcome(mask, eyes, truth):
    if mask < 0:
        return 'miss'
    if mask == 0:
        return 'face'
    if mask in (1, 2):
        return 'correct_single' if accurate(eyes, truth)[mask - 1] else 'wrong_single'
    return 'correct' if accurate(eyes, truth).all() else 'wrong'


def compare(old, new, rows, *, cover=False):
    changes = Counter()
    widths = defaultdict(Counter)
    occlusion = Counter()
    for frame, rects, truth in rows:
        width = int(rects[0, 1, 0] - rects[0, 0, 0])
        before, after = old.predict(frame), new.predict(frame)
        if not np.array_equal(before[1], after[1]) or not np.array_equal(before[3], after[3]):
            raise AssertionError('Face search changed')
        a, b = (outcome(mask, eyes, truth) for mask, _, eyes, _ in (before, after))
        changes[a + '_to_' + b] += 1
        widths[width]['frames'] += 1
        widths[width]['old_correct'] += int(a == 'correct')
        widths[width]['new_correct'] += int(b == 'correct')
        widths[width]['old_wrong'] += int(a == 'wrong')
        widths[width]['new_wrong'] += int(b == 'wrong')
        if cover:
            x, y = np.rint(truth[0]).astype(int)
            r = width // 7
            covered = frame.copy()
            covered[max(0, y-r):y+r+1, max(0, x-r):x+r+1] = int(frame.mean())
            for label, replay in [('old', old), ('new', new)]:
                mask, _, eyes, _ = replay.predict(covered)
                occlusion[label + '_boxes'] += int(mask >= 0)
                occlusion[label + '_pairs'] += int(mask == 3)
                occlusion[label + '_singles'] += int(mask in (1, 2))
                occlusion[label + '_covered_slot'] += int(mask > 0 and bool(mask & 1))
                occlusion[label + '_visible_hit'] += int(mask > 0 and mask & 2 and accurate(eyes, truth)[1])
    return dict(changes=changes, widths=dict(sorted(widths.items())), covered_left_eye=occlusion)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('upstream', 'model', 'cascade', 'data'):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    if not (args.model / 'pair_weights.h').is_file():
        parser.error('Run fit_pairs.py first')
    with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
        old = Replay(Path(a), args.upstream, args.cascade, args.model, verify_pairs=False)
        new = Replay(Path(b), args.upstream, args.cascade, args.model)
        report = dict(calibration=compare(old, new, portraits(args.data, 'cal')),
                      original=compare(old, new, portraits(args.data), cover=True))
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
