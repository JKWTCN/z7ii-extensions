"""Compare the last face-only retry to a previous build on identical inputs."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import tempfile

import numpy as np
from PIL import Image

from fit import ROOT, accurate
from samples import cuhk
from search_replay import Replay, translate
from side_replay import score, screen_frames

# Local Commons files only. Seconds from first video PTS, half-open.
CLIPS = dict(guiyang=(164, 176), couples=(1, 14), seoul=(0, 6),
             taichung=(53, 68), xian=(22, 32), kyoto=(0, 12))


def clip_frames(path, start, stop):
    import av

    with av.open(str(path)) as source:
        origin, last = None, -1
        for raw in source.decode(video=0):
            if origin is None:
                origin = raw.time
            ms = round(1000*(raw.time-origin))
            if ms >= stop*1000:
                break
            bucket = (ms-start*1000)//100
            if bucket <= last:
                continue
            last = bucket
            image = raw.to_image()
            scale = min(384/image.width, 256/image.height)
            w, h = round(image.width*scale), round(image.height*scale)
            x, y = (384-w)//2, (256-h)//2
            frame = np.zeros((256, 384), np.uint8)
            frame[y:y+h, x:x+w] = image.convert('L').resize((w, h), Image.Resampling.BOX)
            yield ms, frame


def compare(before, after):
    """Permit only face-only -> two measured eyes, with identical tracker state."""
    mask, box, xy, stats = before
    if not np.array_equal(box, after[1]) or not np.array_equal(stats, after[3]):
        raise AssertionError('Face or search statistics changed')
    if mask == 0 and after[0] == 3:
        return True
    if mask != after[0] or not np.array_equal(xy, after[2]):
        raise AssertionError('Existing eye result changed')
    return False


def arm_cost(worker, frame, result):
    mask, box, eyes, stats = result
    epoch = 13 if stats[0] in (3, 4) else 12
    actual, cost, stack = worker.run(frame, box, search=(epoch, 0, 1, 6, 1))
    if actual != (mask, 0, 1, *eyes.ravel(), *box, 0):
        raise AssertionError((actual, result))
    return cost, stack


def sequence(models, frames, workers=None):
    prior, current, neural = models
    report = {k: Counter(eye_frames=0, pairs=0) for k in ('before', 'after', 'neural')}
    changes = report['changes'] = Counter()
    last, digest = None, hashlib.sha256()
    costs = {}
    for ms, frame in frames:
        digest.update(ms.to_bytes(4, 'little'))
        digest.update(frame)
        warm = last is not None and ms-last <= 180
        changes['gaps_over_180ms'] += int(last is not None and not warm)
        last = ms
        a, b = prior.predict(frame, 3+int(warm)), current.predict(frame, 3+int(warm))
        ref = neural.predict(frame, 0)
        for key, result in [('before', a), ('after', b), ('neural', ref)]:
            score(report[key], result)
        gained = compare(a, b)
        changes['added_pairs'] += int(gained)
        if a[0] == 0 and ref[0] > 0:
            changes['neural_eye_vs_face_only'] += 1
            changes['below_20px'] += int(a[1][2] < 20)
            changes['recovered'] += int(gained)
            origin = 'borrowed' if a[3][0] in (3, 4) else 'cascade'
            changes[origin+'_eligible'] += int(a[1][2] >= 20)
            changes[origin+'_recovered'] += int(gained)
            if gained and ref[0] == 3:
                changes['within_neural_tolerance'] += int(accurate(b[2], ref[2]).all())
        # Isolate eye work on every prior abstention, including rejections.
        if workers and a[0] == 0:
            category = 'added' if gained else 'withheld'
            for key, worker, result in zip(('before', 'after'), workers, (a, b)):
                cost, stack = arm_cost(worker, frame, result)
                c = costs.setdefault(category+'_'+key, Counter())
                c['frames'] += 1
                c['total_instructions'] += cost
                c['max_instructions'] = max(c['max_instructions'], cost)
                c['max_stack'] = max(c['max_stack'], stack)
    if last is None:
        raise ValueError('No video frames in selected interval')
    report['timestamped_luma_sha256'] = digest.hexdigest()
    if costs:
        report['arm_eye_stage'] = costs
    return report


def portraits(models, data):
    """Cold frames. A covered-side output counts as an error regardless of location."""
    prior, current, _ = models
    report = {}
    for name, widths in [('regular', (32, 48, 64, 96, 112)), ('small', (24, 26, 28, 30, 31)),
                         ('mirror_regular', (36, 44, 56, 72, 88)), ('mirror_small', (24, 27, 29, 31))]:
        mirror = name.startswith('mirror')
        rng = np.random.default_rng(914 if mirror else 55)
        clean, covered = Counter(), Counter()
        for image, box, truth in cuhk(data, 'test', widths=widths):
            shift = rng.integers([-96, -40], [97, 41])
            image = translate(image, *shift)
            truth += shift
            if mirror:
                image = image[:, ::-1].copy()
                truth = truth[::-1].copy()
                truth[:, 0] = 383-truth[:, 0]
            for occluded, counts in [(False, clean), (True, covered)]:
                if occluded:
                    x, y = np.rint(truth[int(mirror)]).astype(int)
                    r = box[2]//7
                    image[y-r:y+r+1, x-r:x+r+1] = int(image.mean())
                a, b = prior.predict(image, 3), current.predict(image, 3)
                counts['frames'] += 1
                counts['prior_face_only'] += int(a[0] == 0)
                added = compare(a, b)
                counts['added_pairs'] += int(added)
                counts['added_wrong'] += int(added and (occluded or not accurate(b[2], truth).all()))
                if occluded:
                    for key, mask in [('before', a[0]), ('after', b[0])]:
                        counts[key+'_covered_eye'] += int(mask > 0 and (mask & (1 << int(mirror))) != 0)
        report[name], report[name+'_covered'] = clean, covered
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('upstream', 'prior', 'model', 'cascade'):
        parser.add_argument(name, type=Path)
    for name in ('screen', 'clips', 'data'):
        parser.add_argument('--'+name, type=Path)
    parser.add_argument('--arm', action='store_true', help='Measure every screen face-only case on A9')
    args = parser.parse_args()
    if not (args.screen or args.data or args.clips) or (args.arm and not args.screen):
        parser.error('Supply a replay input, including --screen for --arm')
    if not (args.model/'pair_weights.h').is_file():
        parser.error('Expected a fitted pair verifier')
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
        # The reference build resolves neural headers from upstream first.
        models.append(Replay(Path(tmp), args.upstream, args.cascade, args.model))
        if args.screen:
            report['screen'] = sequence(models, screen_frames(args.screen), workers)
        if args.clips:
            report['clips'] = {key: sequence(models, clip_frames(args.clips/(key+'.webm'), *interval))
                               for key, interval in CLIPS.items() if (args.clips/(key+'.webm')).is_file()}
            if not report['clips']:
                parser.error('No recognized clip names')
        if args.data:
            report['cuhk'] = portraits(models, args.data)
        print(json.dumps(report, indent=2))
        if any(row['added_wrong'] for row in report.get('cuhk', {}).values()):
            raise SystemExit('New out-of-tolerance or covered eye on labeled portraits')


if __name__ == '__main__':
    main()
