"""Check the independent worker on a strict Thumb A9 CPU including tracking and reacquisition."""
import argparse
import json
from pathlib import Path
import tempfile

import numpy as np
from unicorn.arm_const import UC_CPU_ARM_CORTEX_A9

from arm_check import Worker, build, FULL
from fit import ROOT, accurate
from samples import backgrounds
from search_replay import Replay, mixed_light, overlaps, portraits, translate, wider


def probes(replay, data, coco, images=None, labels=None):
    pair = face = None
    for frame, _, truth in portraits(data):
        mask, box, eyes, _ = replay.predict(frame)
        if mask == 3 and accurate(eyes, truth).all() and 48 <= box[2] <= 96 and pair is None:
            pair = frame
        if mask == 0 and face is None:
            face = frame
        if pair is not None and face is not None:
            break
    if pair is None or face is None:
        raise ValueError('Expected both a face-only response and a correct pair')
    # Advance capture ticks in 65 ms increments, including across wrap.
    for i in range(5):
        yield ['acquire', 'track_1', 'track_2', 'track_3', 'refresh'][i], translate(pair, 3*i, 2*i), FULL, 12, 1, 6, 65
    yield 'new_epoch', pair, FULL, 20, 1, 6, 65
    yield 'new_focus', pair, FULL, 20, 2, 6, 65
    yield 'new_area', pair, FULL, 20, 2, 4, 65
    yield 'new_roi', pair, (1, 0, 384, 256), 20, 2, 4, 65
    yield 'expired', pair, (1, 0, 384, 256), 20, 2, 4, 181
    yield 'no_eye_stage', pair, FULL, 20, 2, 4, 65
    yield 'lost', np.full_like(pair, 60), FULL, 20, 2, 4, 65
    yield 'after_miss', face, FULL, 20, 2, 4, 65
    yield 'outside_roi', pair, (0, 0, 40, 40), 20, 2, 4, 65
    yield 'background', next(backgrounds(coco))[0], FULL, 20, 2, 4, 65
    yield 'quarter', pair//4, FULL, 20, 2, 4, 65
    for shadow, epoch in [(True, 28), (False, 36)]:
        for frame, _, eyes in mixed_light(data, shadow):
            mask, _, xy, _ = replay.predict(frame)
            if mask == 3 and accurate(xy, eyes).all():
                yield 'shadow_face' if shadow else 'dark_background', frame, FULL, epoch, 2, 4, 65
                break
        else:
            raise AssertionError('No correct mixed-light pair found')
    if images:
        small = busy = single = None
        paired = replay.verify_pairs
        for frame, rects in wider(images, labels):
            mask, box, _, stats = replay.predict(frame)
            if paired and single is None and mask in (1, 2) and overlaps(box, rects).any():
                single = frame
            if (small is None and mask == 0 and 16 <= box[2] < 20 and overlaps(box, rects).any() and
                    replay.predict(translate(frame, 3, 2), 2)[3][0] == 1):
                small = frame
            if busy is None and stats[2] and mask == 3:
                busy = frame
            if small is not None and busy is not None and (not paired or single is not None):
                break
        else:
            raise AssertionError('Missing small-face, single-eye or tree-limit probe')
        yield 'small_face', small, FULL, 44, 2, 4, 65
        yield 'track_small', translate(small, 3, 2), FULL, 44, 2, 4, 65
        yield 'budget_with_eyes', busy, FULL, 52, 2, 4, 65
        if paired:
            yield 'single_eye', single, FULL, 60, 2, 4, 65
    # A new epoch must restart the original grid even after several misses.
    yield 'face_only', face, FULL, 68, 2, 4, 65


def verify(args, tmp):
    replay = Replay(tmp, args.upstream, args.cascade, args.model)
    target = build(tmp, ROOT / 'extensions', 'cortex-a9', 'search', args.model, search=True)
    worker = Worker(target, UC_CPU_ARM_CORTEX_A9)
    rows = {}
    now = 0xffffff80
    for label, frame, roi, epoch, focus, area, delta in probes(
            replay, args.data, args.coco, args.wider, args.labels):
        now = (now + delta) & 0xffffffff
        signed = now if now < 2**31 else now - 2**32
        warm = label.startswith('track_') or label in ('refresh', 'lost', 'after_miss', 'quarter')
        mask, box, eyes, stats = replay.predict(frame, 2 if warm else 1, roi)
        want_eyes = label != 'no_eye_stage'
        if not want_eyes:
            mask = 0
            eyes.fill(0)
        result, instructions, used = worker.run(frame, (0,)*4, roi, search=(epoch, signed, focus, area, want_eyes))
        expected = (max(mask, 0), 0, int(mask >= 0), *eyes.ravel(), *box, stats[0])
        kind = 2 if label == 'refresh' else int(label.startswith('track_'))
        if result != expected or result[-1] != kind or (label == 'refresh' and mask != 3):
            raise AssertionError((label, result, expected))
        if label in ('lost', 'outside_roi') and mask >= 0:
            raise AssertionError('Reused a face on a miss')
        if label == 'single_eye' and mask not in (1, 2):
            raise AssertionError('Expected exactly one eye')
        if label == 'face_only' and mask != 0:
            raise AssertionError('Expected a confirmed face without eyes')
        if label in ('small_face', 'track_small') and (mask or not 16 <= box[2] < 20):
            raise AssertionError('Expected a face without eyes')
        if stats[1] > 65536 or (label == 'budget_with_eyes' and not stats[2]):
            raise AssertionError('Unexpected tree budget')
        rows[label] = dict(instructions=instructions, stack_bytes=used, mask=mask, trees=int(stats[1]))
    return rows


def compare_cost(args, tmp):
    """Run the two eye stages on a shared sample, including rejections."""
    rng = np.random.default_rng(402)
    cases = []
    report = {}
    for label, enabled in [('ridge3', False), ('ridge4', True)]:
        folder = tmp / label
        folder.mkdir()
        replay = Replay(folder, args.upstream, args.cascade, args.model, verify_pairs=enabled)
        target = build(folder, ROOT / 'extensions', 'cortex-a9', label, args.model,
                       search=True, pair_cost=True, verify_pairs=enabled)
        worker = Worker(target, UC_CPU_ARM_CORTEX_A9)
        if not enabled:
            seen = 0
            for image, _, _ in portraits(args.data):
                if replay.predict(image)[0] < 0:
                    continue
                seen += 1
                if seen <= args.pair_cost:
                    cases.append(image)
                elif (index := rng.integers(seen)) < args.pair_cost:
                    cases[index] = image
        costs = []
        pairs = peak = 0
        for frame in cases:
            mask, box, eyes, _ = replay.predict(frame)
            result, count, stack = worker.run(frame, box, search=(12, 0, 1, 6, 1))
            if result != (mask, 0, 1, *eyes.ravel(), *box, 0):
                raise AssertionError((label, result, mask, box, eyes))
            pairs += int(mask == 3)
            costs.append(count)
            peak = max(peak, stack)
        report[label] = dict(faces=len(cases), pairs=pairs, mean=round(float(np.mean(costs))),
                             minimum=min(costs), maximum=max(costs), peak_stack=peak)
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for param in ('upstream', 'model', 'cascade', 'data', 'coco'):
        parser.add_argument(param, type=Path)
    parser.add_argument('--wider', type=Path, help='WIDER validation images for the small-face probes')
    parser.add_argument('--labels', type=Path, help='WIDER validation labels')
    parser.add_argument('--pair-cost', type=int, default=0, metavar='N',
                        help='Also compare eye stage instruction counts on N detected faces')
    args = parser.parse_args()
    if bool(args.wider) != bool(args.labels):
        parser.error('supply --wider and --labels together')
    if args.pair_cost < 0 or (args.pair_cost and not (args.model / 'pair_weights.h').is_file()):
        parser.error('--pair-cost requires a positive count and pair_weights.h')
    with tempfile.TemporaryDirectory() as folder:
        result = verify(args, Path(folder))
        if args.pair_cost:
            result['eye_stage'] = compare_cost(args, Path(folder))
        print(json.dumps(result, indent=2))
