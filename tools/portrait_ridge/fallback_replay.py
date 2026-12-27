"""Replay verified face fallback with isolated detector state for each sequence."""
import argparse
from collections import Counter, defaultdict
from itertools import islice
import json
from pathlib import Path
import tempfile

import numpy as np

from samples import animals, backgrounds
from search_replay import Replay, portraits as translated_portraits, translate
from side_replay import portraits, score, screen_frames, small_faces


def sequence(models, path):
    data = list(screen_frames(path))
    report, masks = {}, {}
    for name, (model, mode) in models.items():
        for tracked in ([False, True] if mode else [False]):
            # The C replay owns one static tracker. Finish each pass before
            # resetting it. A capture gap beyond the camera age limit resets it.
            key = name + ('_tracked' if tracked else '')
            total, segment, bins = Counter(), Counter(), defaultdict(Counter)
            previous = None
            masks[key] = []
            for ms, frame in data:
                warm = tracked and previous is not None and ms - previous <= 180
                result = model.predict(frame, mode + int(warm))
                masks[key].append(result[0])
                score(total, result)
                if 35000 <= ms < 50000:
                    score(segment, result)
                cell = bins[ms // 5000 * 5]
                cell['frames'] += 1
                cell['eye_frames'] += int(result[0] > 0)
                previous = ms
            report[key] = dict(total=total, seconds_35_50=segment, five_second_bins=bins)
    a, b, c = (np.array(masks[k]) for k in ('independent_tracked', 'fallback_tracked', 'neural'))
    report['changes'] = dict(gained=int(((a <= 0) & (b > 0)).sum()), lost=int(((a > 0) & (b <= 0)).sum()),
                             neural_eye_vs_no_face=int(((c > 0) & (b < 0)).sum()),
                             neural_eye_vs_face_only=int(((c > 0) & (b == 0)).sum()),
                             fallback_eye_vs_neural_miss=int(((b > 0) & (c <= 0)).sum()),
                             gaps_over_180_ms=int((np.diff([t for t, _ in data]) > 180).sum()))
    return report


def controls(models, frames):
    """A cold fallback must equal the independent result whenever a face exists.
    On every miss, compare box-only inference to a separate full neural build.
    """
    counts = defaultdict(Counter)
    for frame in frames:
        results = {}
        for key, (model, mode) in models.items():
            results[key] = model.predict(frame, mode)
            score(counts[key], results[key])
        before, after, neural = (results[k] for k in ('independent', 'fallback', 'neural'))
        if before[0] >= 0:
            assert after[3][0] == 0 and after[0] == before[0]
            np.testing.assert_array_equal(after[1], before[1])
            np.testing.assert_array_equal(after[2], before[2])
        else:
            assert after[3][0] == (3 if neural[0] >= 0 else 5)
            np.testing.assert_array_equal(after[1], neural[1])
    return counts


def motion(trial, data):
    """Follow every rescued CUHK subject through three translations and a rescan."""
    start, follow, rescan = Counter(), Counter(), Counter()
    for frame, _, truth in translated_portraits(data):
        first = trial.predict(frame, 3)
        if first[3][0] != 3:
            continue
        score(start, first, truth)
        for step in range(1, 5):
            shift = [3*step, 2*step]
            result = trial.predict(translate(frame, *shift), 4)
            counts = follow if step < 4 else rescan
            score(counts, result, truth + shift)
            if result[3][0] == 4:
                error = np.linalg.norm(result[1][:2] - first[1][:2] - shift)
                counts['tracked_within_2px'] += int(error <= 2)
    return dict(initial=start, next_three=follow, fourth=rescan)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('upstream', 'model', 'cascade'):
        parser.add_argument(name, type=Path)
    for name in ('screen', 'data', 'coco', 'animals', 'wider', 'labels'):
        parser.add_argument('--' + name, type=Path)
    args = parser.parse_args()
    if bool(args.wider) != bool(args.labels):
        parser.error('Supply --wider and --labels together')
    if not any((args.screen, args.data, args.coco, args.animals, args.wider)):
        parser.error('Supply at least one replay input')
    if not (args.model / 'pair_weights.h').is_file():
        parser.error('Supply the same pair verifier for all prototype passes')
    with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
        baseline = Replay(Path(a), args.upstream, args.cascade, args.model)
        trial = Replay(Path(b), args.upstream, args.cascade, args.model, fallback=True)
        models = dict(neural=(baseline, 0), independent=(trial, 1),
                      original_windows=(trial, 5), fallback=(trial, 3))
        report = {}
        if args.screen:
            report['screen'] = sequence(models, args.screen)
            controls(models, (frame for _, frame in screen_frames(args.screen)))
        if args.coco:
            # backgrounds yields eighteen synthetic boxes per image. Use the image once.
            rows = islice(backgrounds(args.coco), 0, None, 18)
            report['no_person_label'] = controls(models, (frame for frame, _, _ in rows))
        if args.animals:
            report['pets'] = controls(models, (frame for frame, _, _ in animals(args.animals)))
        if args.data:
            report['cuhk'] = portraits(models, args.data)
            report['motion'] = motion(trial, args.data)
        if args.wider:
            report['wider'] = small_faces(models, args.wider, args.labels)
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
