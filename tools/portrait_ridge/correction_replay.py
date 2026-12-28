"""Compare accepted eye coordinates against the pre-correction worker."""
import argparse
from collections import Counter
import ctypes as ct
import hashlib
import json
from pathlib import Path
import tempfile

import numpy as np
from PIL import Image

from context_replay import CLIPS, arm_cost, clip_frames
from fit import BOX, EYES, FRAME, ROOT, TABLE, accurate
from samples import cuhk
from search_replay import Replay, translate
from side_replay import score, screen_frames


def compare(a, b):
    mask, box, eyes, stats = a
    if mask != b[0] or not np.array_equal(box, b[1]) or not np.array_equal(stats, b[3]):
        raise AssertionError(('Changed acquisition or eye mask', a, b))
    if np.array_equal(eyes, b[2]):
        return False
    if (mask != 3 or np.abs(b[2]-eyes).max() > 1 or
            (2*np.abs(b[2]-box[:2]) >= box[2:]).any()):
        raise AssertionError(('Invalid correction', a, b))
    return True


def tracked(models, frames, mode, workers=()):
    totals = {name: Counter(faces=0, eye_frames=0, pairs=0) for name in ('prior', 'current', 'neural')}
    changes = Counter(moved=0, common_pairs=0)
    previous, last = None, None
    motion = [[], []]
    digest = hashlib.sha256()
    for ms, frame in frames:
        digest.update(ms.to_bytes(4, 'little'))
        digest.update(frame)
        warm = last is not None and ms-last <= 180
        changes['gaps'] += int(last is not None and not warm)
        last = ms
        a, b = [model.predict(frame, mode+int(warm)) for model in models[:2]]
        ref = models[2].predict(frame, 0)
        changes['moved'] += int(compare(a, b))
        for counts, result in zip(totals.values(), (a, b, ref)):
            score(counts, result)
        if a[0] == ref[0] == 3:
            changes['common_pairs'] += 1
            for name, result in [('prior', a), ('current', b)]:
                totals[name]['agree_neural'] += int(accurate(result[2], ref[2]).all())
        # Subtract face translation. Exclude cold starts and re-acquisitions.
        if a[0] == 3:
            offsets = [result[2]-result[1][:2] for result in (a, b)]
            if warm and previous is not None and a[3][0] in (1, 2, 4):
                for values, old, new in zip(motion, previous, offsets):
                    values.extend(np.linalg.norm(new-old, axis=1))
            previous = offsets
        else:
            previous = None
        if a[0] >= 0:
            for name, worker, result in zip(('prior', 'current'), workers, (a, b)):
                cost, stack = arm_cost(worker, frame, result)
                totals[name]['eye_instructions'] += cost
                totals[name]['max_stack'] = max(stack, totals[name]['max_stack'])
    if last is None:
        raise ValueError('Empty video interval')
    changes['tracked_transitions'] = len(motion[0]) // 2
    for name, values in zip(('prior', 'current'), motion):
        if values:
            totals[name]['motion_px'] = round(float(np.mean(values)), 3)
            totals[name]['p95_px'] = round(float(np.quantile(values, .95)), 3)
    return dict(**totals, changes=changes, timestamped_luma_sha256=digest.hexdigest())


def portraits(models, archive):
    report = {}
    for name, widths in [('regular', (32, 48, 64, 96, 112)), ('small', (24, 26, 28, 30, 31)),
                         ('mirror_regular', (36, 44, 56, 72, 88)), ('mirror_small', (24, 27, 29, 31))]:
        mirror = name.startswith('mirror')
        rng = np.random.default_rng(914 if mirror else 55)
        for i, (image, box, truth) in enumerate(cuhk(archive, 'test', widths=widths)):
            shift = rng.integers([-96, -40], [97, 41])
            image = translate(image, *shift)
            truth += shift
            if mirror:
                image = image[:, ::-1].copy()
                truth = truth[::-1].copy()
                truth[:, 0] = 383-truth[:, 0]
            cases = {name: image}
            if not mirror:
                x = (np.arange(384)-box[0]-shift[0])/box[2]
                weight = .25 + .75*np.clip(.5 + (1-2*(i % 2))*3*x, 0, 1)
                cases[name+'_shadow'] = np.rint(image*weight).astype(np.uint8)
            covered = image.copy()
            x, y = np.rint(truth[int(mirror)]).astype(int)
            r = box[2]//7
            covered[y-r:y+r+1, x-r:x+r+1] = int(image.mean())
            cases[name+'_covered'] = covered
            for key, frame in cases.items():
                row = report.setdefault(key, Counter())
                a, b = [model.predict(frame, 3) for model in models[:2]]
                row['frames'] += 1
                row['moved'] += int(compare(a, b))
                if key.endswith('_covered'):
                    row['covered_eye'] += int(a[0] > 0 and (a[0] & (1 << int(mirror))) != 0)
                elif a[0] == 3:
                    old, new = [accurate(result[2], truth).all() for result in (a, b)]
                    errors = [np.linalg.norm(result[2]-truth, axis=1).mean() for result in (a, b)]
                    row['error_before'] += float(errors[0])
                    row['error_after'] += float(errors[1])
                    row['closer'] += int(errors[1] < errors[0])
                    row['farther'] += int(errors[1] > errors[0])
                    row['pairs'] += 1
                    row['fixed'] += int(new and not old)
                    row['lost'] += int(old and not new)
                    row['correct_before'] += int(old)
                    row['correct_after'] += int(new)
    for row in report.values():
        if row['pairs']:
            for suffix in ('before', 'after'):
                row['mean_px_'+suffix] = round(row.pop('error_'+suffix) / row['pairs'], 4)
    return report


def tiny_faces(model, archive):
    """Keep actual sub-20 px detections fixed. Simulate matched crops at 2x density."""
    crop = model.lib.crop_eyes
    crop.argtypes = [FRAME, BOX, ct.c_int, EYES, TABLE, ct.c_int]
    rng = np.random.default_rng(55)
    report = {name: Counter(eye_frames=0, pairs=0, correct_pairs=0, wrong_eye_frames=0)
              for name in ('enlarged', 'source')}
    center = np.array([192, 128])
    rows = cuhk(archive, 'test', widths=(16, 18, 20, 22, 23), include_source=True)
    for frame, _, truth, source, resized, origin in rows:
        shift = rng.integers([-96, -40], [97, 41])
        mask, box, _, stats = model.predict(translate(frame, *shift), 3)
        if mask < 0 or box[2] >= 20:
            continue
        if mask != 0:
            raise AssertionError('Unexpected eye below the camera cutoff')
        # Keep the same rounded image dimensions, pixel centres and crop in
        # both trials. Only the second trial has access to the source detail.
        width, height = 2*np.array(resized.shape[::-1])
        anchor = 2*(box[:2]-origin-shift) + 1
        xs = (np.arange(384)-center[0]+anchor[0]).clip(0, width-1)
        ys = (np.arange(256)-center[1]+anchor[1]).clip(0, height-1)
        target = np.array([*center, *(2*box[2:])], np.int32)
        for key, image in [('enlarged', Image.fromarray(resized)), ('source', source)]:
            dense = np.asarray(image.resize((width, height), Image.Resampling.BILINEAR))
            out = np.zeros((2, 3), np.int32)
            bits = crop(dense[ys[:, None], xs], target, int(stats[0] == 3), out, model.table, model.gate)
            xy = np.rint((out[:, :2]-center+anchor+.5)/2-.5+origin+shift)
            score(report[key], (bits, box, xy, stats), truth+shift)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('upstream', 'prior', 'model', 'cascade'):
        parser.add_argument(name, type=Path)
    for name in ('screen', 'clips', 'data'):
        parser.add_argument('--'+name, type=Path)
    parser.add_argument('--arm', action='store_true', help='Count A9 eye work on every backup screen box')
    args = parser.parse_args()
    if not (args.screen or args.data or args.clips) or (args.arm and not args.screen):
        parser.error('Supply a replay input, including --screen for --arm')
    if '#define PAIR_STEP_Q16' not in (args.model/'pair_weights.h').read_text():
        parser.error('Supply the verifier with the correction coefficients')
    with tempfile.TemporaryDirectory() as tmp:
        models, workers, report = [], [], {}
        for i, src in enumerate((args.prior, ROOT/'extensions')):
            folder = Path(tmp)/str(i)
            folder.mkdir()
            models.append(Replay(folder, args.upstream, args.cascade, args.model,
                                 trial=src, fallback=True))
            if args.arm:
                from arm_check import build, Worker, UC_CPU_ARM_CORTEX_A9

                target = build(folder, src, 'cortex-a9', 'eyes', args.model, search=True, pair_cost=True)
                workers.append(Worker(target, UC_CPU_ARM_CORTEX_A9))
        models.append(Replay(Path(tmp), args.upstream, args.cascade, args.model))
        if args.screen:
            report['screen'] = tracked(models, screen_frames(args.screen), 3, workers)
            report['independent'] = tracked(models, screen_frames(args.screen), 1)
        if args.clips:
            report['clips'] = {key: tracked(models, clip_frames(args.clips/(key+'.webm'), *interval), 3)
                               for key, interval in CLIPS.items() if (args.clips/(key+'.webm')).is_file()}
            if not report['clips']:
                parser.error('No recognized clip names')
        if args.data:
            report['cuhk'] = portraits(models, args.data)
            report['simulated_2x'] = tiny_faces(models[1], args.data)
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
