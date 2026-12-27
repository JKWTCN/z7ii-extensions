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
from search_replay import Replay, mixed_light, portraits, translate


def probes(replay, data, coco):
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
    yield 'face_only', face, FULL, 20, 2, 4, 65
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


def verify(args, tmp):
    replay = Replay(tmp, args.upstream, args.cascade, args.model)
    target = build(tmp, ROOT / 'extensions', 'cortex-a9', 'search', args.model, search=True)
    worker = Worker(target, UC_CPU_ARM_CORTEX_A9)
    rows = {}
    now = 0xffffff80
    for label, frame, roi, epoch, focus, area, delta in probes(replay, args.data, args.coco):
        now = (now + delta) & 0xffffffff
        signed = now if now < 2**31 else now - 2**32
        warm = label.startswith('track_') or label in ('refresh', 'lost', 'face_only')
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
        rows[label] = dict(instructions=instructions, stack_bytes=used, mask=mask, trees=int(stats[1]))
    return rows


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for param in ('upstream', 'model', 'cascade', 'data', 'coco'):
        parser.add_argument(param, type=Path)
    with tempfile.TemporaryDirectory() as folder:
        print(json.dumps(verify(parser.parse_args(), Path(folder)), indent=2))
