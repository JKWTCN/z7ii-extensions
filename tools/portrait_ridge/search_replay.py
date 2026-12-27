"""Compare one full-frame People AF proposal per image, without a supplied face."""
import argparse
from collections import Counter
from io import BytesIO
from itertools import islice
import json
from pathlib import Path
import tempfile
from zipfile import ZipFile

import numpy as np
from PIL import Image

from fit import ROOT, accurate, compile_replay
from samples import animals, backgrounds, samples

FULL = (0, 0, 384, 256)


def wider(images, labels):
    """Standard WIDER validation boxes only. Keep even the small valid faces."""
    with ZipFile(labels) as archive:
        lines = iter(archive.read('wider_face_split/wider_face_val_bbx_gt.txt').splitlines())
    with ZipFile(images) as archive:
        for name in lines:
            count = int(next(lines))
            boxes = []
            for i in range(max(count, 1)):
                row = list(map(int, next(lines).split()))
                if i < count and not row[7] and row[2] > 0 and row[3] > 0:
                    x, y, w, h = row[:4]
                    boxes.append((x, y, x+w, y+h))
            image = Image.open(BytesIO(archive.read('WIDER_val/images/' + name.decode()))).convert('L')
            scale = min(384/image.width, 256/image.height)
            w, h = round(image.width*scale), round(image.height*scale)
            left, top = (384-w)//2, (256-h)//2
            resized = np.asarray(image.resize((w, h), Image.Resampling.BOX))
            frame = np.pad(resized, ((top, 256-h-top), (left, 384-w-left)), mode='edge')
            rects = np.array(boxes, float).reshape(-1, 2, 2)
            rects = rects * [w/image.width, h/image.height] + [left, top]
            yield frame, rects.clip([0, 0], [384, 256])


def translate(frame, dx, dy):
    x = (np.arange(384) - dx).clip(0, 383)
    y = (np.arange(256) - dy).clip(0, 255)
    return frame[y[:, None], x]


def portraits(data, split='test'):
    rng = np.random.default_rng(55)
    for frame, box, eyes in samples(data, split):
        shift = rng.integers([-96, -40], [97, 41])
        center = box[:2] + shift
        rect = center + np.array([[-.5], [.5]]) * box[2:]
        yield translate(frame, *shift), rect[None], eyes + shift


def mixed_light(data, shadow, split='test'):
    """Use the label only to relight a region. Both detectors see the whole image."""
    x, y = np.arange(384), np.arange(256)
    for frame, rects, eyes in portraits(data, split):
        center = rects[0].mean(axis=0)
        w, h = rects[0, 1]-rects[0, 0]
        # Feather from 1.3 to 1.95 box widths and heights. Avoid a hard outline.
        radius = np.maximum(np.abs(x-center[0])/w, np.abs(y[:, None]-center[1])/h)
        outer = ((radius-.65)/.325).clip(0, 1)
        subject, background = (frame//4, 160+frame//3) if shadow else (frame, frame//16)
        image = np.rint((1-outer)*subject + outer*background).astype(np.uint8)
        yield image, rects, eyes


def overlaps(box, rects):
    lo, hi = box[:2] - .5*box[2:], box[:2] + .5*box[2:]
    area = np.prod(rects[:, 1]-rects[:, 0], axis=1)
    intersection = np.prod(np.maximum(0, np.minimum(hi, rects[:, 1])-np.maximum(lo, rects[:, 0])), axis=1)
    return 2*intersection >= area + np.prod(box[2:]) - intersection


class Replay:
    def __init__(self, tmp, upstream, cascade, model, *, verify_pairs=True, trial=ROOT / 'extensions',
                 fallback=False):
        pairs = model / 'pair_weights.h'
        self.fallback = fallback
        self.verify_pairs = verify_pairs and pairs.is_file()
        self.lib = compile_replay(tmp, upstream, True, cascade=cascade, trial=trial,
                                  pairs=pairs if self.verify_pairs else None, fallback=fallback)
        with np.load(model / 'weights.npz') as weights:
            self.table, self.gate = weights['table'], int(weights['gate'])

    def predict(self, frame, mode=1, roi=FULL):
        if mode not in range(7 if self.fallback else 3):
            raise ValueError('Mode unavailable in this replay build')
        eyes = np.zeros((2, 3), np.int32)
        box, stats = np.zeros((2, 4), np.int32)
        mask = self.lib.fullframe(frame, box, eyes, self.table, self.gate, mode, np.array(roi, np.int32), stats)
        return mask, box, eyes[:, :2], stats


def evaluate(replay, rows, *, motion=False, lighting=False):
    results = [Counter(), Counter()]
    frames = Counter()
    work = []
    for image, rects, *truth in rows:
        frames['images'] += 1
        if rects is not None:
            widths = rects[:, 1, 0]-rects[:, 0, 0]
            eligible = (widths >= 24) & (widths <= 128)
            usable = (rects[:, 1]-rects[:, 0] >= 8).all(axis=1)
            frames['images_with_8px_face'] += int(usable.any())
            frames['valid_boxes'] += len(rects)
            frames['images_with_24_to_128_px_face'] += int(eligible.any())
            if lighting:
                # Observational subset, independent of the detector output.
                # Compare the mean of each label's middle third with the whole canvas.
                dark = np.zeros(len(rects), bool)
                for idx in np.flatnonzero(eligible & usable):
                    lo, hi = rects[idx]
                    x0, y0 = np.floor((2*lo+hi)/3).astype(int)
                    x1, y1 = np.ceil((lo+2*hi)/3).astype(int)
                    dark[idx] = image[y0:y1, x0:x1].mean() < 68
                shaded = dark & (image.mean() >= 68)
                frames['images_with_shaded_face'] += int(shaded.any())
        for mode, counts in enumerate(results):
            mask, box, eyes, stats = replay.predict(image, mode)
            if mode:
                work.append(int(stats[1]))
                counts['budget_stops'] += int(stats[2])
            if mask < 0:
                continue
            counts['boxes'] += 1
            counts['face_only' if not mask else 'pair' if mask == 3 else 'single_eye'] += 1
            if rects is not None:
                matches = overlaps(box, rects)
                counts['iou50'] += int(matches.any())
                counts['iou50_8px'] += int((matches & usable).any())
                counts['unmatched_8px'] += int(usable.any() and not (matches & usable).any())
                counts['iou50_with_24_to_128_px_face'] += int((matches & eligible).any())
                if lighting:
                    counts['iou50_shaded_face'] += int((matches & shaded).any())
            if truth and mask:
                good = accurate(eyes, truth[0])
                counts['correct_eye_frames'] += int(any(mask & (1 << i) and good[i] for i in range(2)))
                counts['correct_pairs'] += int(mask == 3 and good.all())
                counts['wrong_eye_frames'] += int(any(mask & (1 << i) and not good[i] for i in range(2)))
            if motion and mode and matches.any():
                frames['motion_starts'] += 1
                uninterrupted = True
                for step in range(1, 17):
                    offset = min(step, 16-step)
                    shift = np.array([3*offset, 2*offset])
                    moved = translate(image, *shift)
                    result, pos, xy, meta = replay.predict(moved, 2)
                    frames['motion_steps'] += 1
                    frames['track_reuses'] += int(meta[0] == 1)
                    frames['local_verifications'] += int(meta[0] == 2)
                    frames['rescans'] += int(meta[0] == 0)
                    if result >= 0:
                        frames['motion_iou50'] += int(overlaps(pos, rects + shift).any())
                        error = np.linalg.norm(pos[:2]-box[:2]-shift)
                        frames['tracked_within_2px'] += int(meta[0] and error <= 2)
                        frames['motion_correct_pairs'] += int(result == 3 and accurate(xy, truth[0]+shift).all())
                    if step == 16 and uninterrupted and (meta[0] or result != mask or not np.array_equal(pos, box)):
                        raise AssertionError('Expected a fresh search when the original image returns')
                    uninterrupted = uninterrupted and bool(meta[0])
    frames['mean_trees'] = round(float(np.mean(work)))
    frames['max_trees'] = max(work)
    return dict(sample=frames, neural=results[0], independent=results[1])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('upstream', 'model', 'cascade', 'data', 'wider', 'labels'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--coco', type=Path)
    parser.add_argument('--animals', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        replay = Replay(Path(folder), args.upstream, args.cascade, args.model)
        report = dict(wider=evaluate(replay, wider(args.wider, args.labels), lighting=True),
                      wider_quarter=evaluate(replay, ((x//4, r) for x, r in wider(args.wider, args.labels))),
                      cuhk=evaluate(replay, portraits(args.data), motion=True),
                      cuhk_quarter=evaluate(replay, ((x//4, r, t) for x, r, t in portraits(args.data))),
                      shadow_face=evaluate(replay, mixed_light(args.data, True)),
                      dark_background=evaluate(replay, mixed_light(args.data, False)))
        if args.coco:
            report['coco128'] = evaluate(replay, ((x, None) for x, _, _ in islice(backgrounds(args.coco), 0, None, 18)))
        if args.animals:
            report['pets'] = evaluate(replay, ((x, None) for x, _, _ in animals(args.animals)))
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
