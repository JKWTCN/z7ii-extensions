"""Compare two independent searches and a neural reference on identical frames."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import tempfile

import numpy as np
from PIL import Image

from acquisition_replay import groups
from fit import accurate
from samples import cuhk
from search_replay import Replay, overlaps, translate, wider


def score(counts, result, truth=None):
    mask, _, eyes, stats = result
    counts['frames'] += 1
    counts['tracked'] += int(stats[0] in (1, 2, 4))
    if stats[0] >= 3:
        counts['fallback_runs'] += int(stats[0] in (3, 5))
        counts['fallback_boxes'] += int(stats[0] == 3)
        counts['fallback_tracks'] += int(stats[0] == 4)
    if mask < 0:
        return
    counts['faces'] += 1
    if not mask:
        return
    counts['eye_frames'] += 1
    counts['pairs'] += int(mask == 3)
    if truth is not None:
        emitted = (mask & np.array([1, 2])) != 0
        good = accurate(eyes, truth)
        counts['correct_eye_frames'] += int((good & emitted).any())
        counts['correct_pairs'] += int(mask == 3 and good.all())
        counts['wrong_eye_frames'] += int((~good & emitted).any())
        counts['wrong_singles'] += int(mask != 3 and (~good & emitted).any())


def portraits(models, archive):
    report = defaultdict(lambda: defaultdict(Counter))
    for group, widths in [('regular', (32, 48, 64, 96, 112)), ('small', (24, 26, 28, 30, 31))]:
        rng = np.random.default_rng(55)
        rows = cuhk(archive, 'test', widths=widths, include_nose=True)
        for i, (frame, box, points) in enumerate(rows):
            shift = rng.integers([-96, -40], [97, 41])
            frame = translate(frame, *shift)
            truth = points[:2] + shift
            # Projection onto the eye line ignores roll. This is a proxy for
            # asymmetric geometry, not a measured head angle or visibility.
            axis = points[1] - points[0]
            offset = abs((points[2] - points[:2].mean(axis=0)) @ axis)
            asymmetric = offset > .18 * (axis @ axis)
            # Alternate the dark side. Only the test generator sees the label.
            x = (np.arange(384) - box[0] - shift[0]) / box[2]
            weight = .25 + .75 * np.clip(.5 + (1 - 2*(i % 2))*3*x, 0, 1)
            shaded = np.rint(frame*weight).astype(np.uint8)
            for key, image in [(group, frame), (group + '_shadow', shaded)]:
                for name, (model, mode) in models.items():
                    result = model.predict(image, mode)
                    score(report[key][name], result, truth)
                    if asymmetric:
                        score(report[key + '_asymmetric'][name], result, truth)
    return report


def small_faces(models, images, labels):
    """Separate failures to acquire a face from selection of another labeled face."""
    report = defaultdict(lambda: defaultdict(Counter))
    for index, (frame, rects) in enumerate(wider(images, labels)):
        subsets = dict(groups(frame, rects, index))
        if 'target_24_32' not in subsets:
            continue
        results = {name: model.predict(frame, mode) for name, (model, mode) in models.items()}
        targets = subsets['target_24_32']
        for group, selected in [('all', targets), ('shaded', targets & subsets.get('shaded_24_to_128', False))]:
            if not selected.any():
                continue
            reasons = {}
            for name, (mask, box, _, stats) in results.items():
                counts = report[group][name]
                counts['frames'] += 1
                matched = overlaps(box, rects) & subsets['all'] & (mask >= 0)
                if (matched & selected).any():
                    reason = 'matched'
                    counts['with_eyes'] += int(mask > 0)
                    counts['with_pair'] += int(mask == 3)
                elif mask < 0:
                    reason = 'no_box'
                    counts['no_box_at_budget'] += int(stats[2])
                else:
                    reason = 'other_face' if matched.any() else 'unmatched'
                counts[reason] += 1
                reasons[name] = reason
            for name in models:
                if reasons['neural'] == 'matched' and reasons[name] != 'matched':
                    report[group][name]['neural_hit_' + reasons[name]] += 1
    return report


def screen_frames(path):
    """Local 16:9 screen captures named by playback time in milliseconds."""
    files = sorted(path.glob('*.jpg'), key=lambda f: int(f.stem))
    if not files:
        raise ValueError('Expected time-stamped .jpg files')
    last = -1
    for file in files:
        ms = int(file.stem)
        if ms <= last:
            raise ValueError('Expected distinct, nonnegative timestamps')
        last = ms
        with Image.open(file) as image:
            if abs(image.width / image.height - 16/9) > .02:
                raise ValueError('Expected a 16:9 player area')
            luma = image.convert('L').resize((384, 216), Image.Resampling.BOX)
        yield ms, np.pad(np.asarray(luma), ((20, 20), (0, 0)))


def screen(models, path):
    # Run cold and tracked passes separately. A cold prediction resets the
    # library's static search state and would otherwise invalidate tracking.
    data = list(screen_frames(path))
    report, masks = {}, {}
    for name, (model, mode) in models.items():
        for track in ([False, True] if mode else [False]):
            totals, bins = Counter(), defaultdict(Counter)
            previous = None
            name_key = name + ('_tracked' if track else '')
            masks[name_key] = []
            for ms, frame in data:
                warm = track and previous is not None and ms - previous <= 180
                result = model.predict(frame, 2 if warm else mode)
                masks[name_key].append(result[0])
                score(totals, result)
                score(bins[ms // 5000 * 5], result)
                previous = ms
            report[name_key] = dict(total=totals, five_second_bins=bins)
    events = Counter()
    for neural, before, after in zip(masks['neural'], masks['ridge5_tracked'], masks['ridge6_tracked']):
        events['gained'] += int(before <= 0 < after)
        events['lost'] += int(after <= 0 < before)
        if neural > 0 and after <= 0:
            events['neural_eye_vs_' + ('no_box' if after < 0 else 'face_only')] += 1
    report['changes'] = events
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('upstream', 'ridge5', 'model', 'cascade', 'data', 'wider', 'labels'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--screen', type=Path)
    args = parser.parse_args()
    if not (args.model / 'pair_weights.h').is_file():
        parser.error('Supply the same pair verifier for both searches')
    with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
        old = Replay(Path(a), args.upstream, args.cascade, args.model, trial=args.ridge5)
        new = Replay(Path(b), args.upstream, args.cascade, args.model)
        models = dict(neural=(new, 0), ridge5=(old, 1), ridge6=(new, 1))
        report = dict(cuhk=portraits(models, args.data), wider=small_faces(models, args.wider, args.labels))
        if args.screen:
            report['screen'] = screen(models, args.screen)
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
