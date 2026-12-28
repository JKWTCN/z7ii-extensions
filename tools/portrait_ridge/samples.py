"""Local inputs only. Yield (384x256 luma, native face proxy, two eye labels)."""
from io import BytesIO
from pathlib import Path
from zipfile import ZipFile

import numpy as np
from PIL import Image


def cuhk(archive: Path, split: str, *, widths=(32, 48, 64, 96, 112), include_nose=False,
         include_source=False):
    """Preserve the CUHK validation list for the final replay. Split by JPEG CRC."""
    with ZipFile(archive) as data:
        def records(name):
            for line in data.read(name + 'ImageList.txt').decode('ascii').splitlines():
                path, *fields = line.split()
                info = data.getinfo(path.replace('\\', '/'))
                yield info, list(map(float, fields))

        seen = {info.CRC for info, _ in records('test')} if split != 'test' else set()
        for info, fields in records('test' if split == 'test' else 'train'):
            if info.CRC in seen:
                continue
            seen.add(info.CRC)
            if split != 'test' and (info.CRC % 10 == 0) != (split == 'cal'):
                continue
            x0, x1, y0, y1, *points = fields
            # Scale by box size, never by the ground-truth eye positions.
            width = widths[(info.CRC // 10) % len(widths)]
            scale = width / (x1 - x0)
            image = Image.open(BytesIO(data.read(info))).convert('L')
            nw, nh = round(image.width * scale), round(image.height * scale)
            sx, sy = nw / image.width, nh / image.height
            resized = np.asarray(image.resize((nw, nh), Image.Resampling.BILINEAR))
            ox, oy = 192 - round((x0 + x1) * sx / 2), 128 - round((y0 + y1) * sy / 2)
            xs = (np.arange(384) - ox).clip(0, nw - 1)
            ys = (np.arange(256) - oy).clip(0, nh - 1)
            frame = resized[ys[:, None], xs]
            landmarks = points[:6] if include_nose else points[:4]
            truth = (np.array(landmarks).reshape(-1, 2) + .5) * [sx, sy] - .5 + [ox, oy]
            sample = frame, np.array([192, 128, width, round((y1 - y0) * sy)], np.int32), truth
            if include_source:
                yield (*sample, image, resized, np.array([ox, oy]))
            else:
                yield sample


def prepared(directory: Path, split: str):
    """Read tools/people_twostage/prepare.py CSR output, including eye visibility."""
    prefix = 'val_wf' if split == 'test' else 'train_pos'
    frames, offsets, recs = (np.load(directory / f'{prefix}-{suffix}.npy', mmap_mode='r')
                              for suffix in ('frames', 'offsets', 'recs'))
    if (frames.shape[1:] != (256, 384) or frames.dtype != np.uint8 or
            not frames.flags.c_contiguous or recs.shape[1:] != (12,) or
            offsets.shape != (len(frames) + 1,) or offsets[0] != 0 or
            offsets[-1] != len(recs) or (offsets[1:] < offsets[:-1]).any()):
        raise ValueError('Invalid people_twostage frames or labels')
    for i, frame in enumerate(frames):
        if split != 'test' and (i % 10 == 0) != (split == 'cal'):
            continue
        for row in recs[offsets[i]:offsets[i+1]]:
            x0, y0, x1, y1, face, lx, ly, lv, rx, ry, rv, labeled = row
            if not (face and labeled and lv and rv and np.isfinite(row).all() and
                    0 <= lx < rx < 384 and 0 <= ly < 256 and 0 <= ry < 256):
                continue
            box = np.rint([(x0+x1)/2, (y0+y1)/2, x1-x0, y1-y0]).astype(np.int32)
            if (0 <= box[0] < 384 and 0 <= box[1] < 256 and
                    16 <= box[2] <= 128 and 2 <= box[3] <= 192):
                yield frame, box, np.array([[lx, ly], [rx, ry]], float)


def samples(source: Path, split: str):
    return prepared(source, split) if source.is_dir() else cuhk(source, split)


def backgrounds(archive: Path):
    """Probe plausible but spurious native boxes on COCO128 images without person labels."""
    with ZipFile(archive) as data:
        for name in sorted(data.namelist()):
            if not name.startswith('coco128/images/') or not name.endswith('.jpg'):
                continue
            label = name.replace('/images/', '/labels/').replace('.jpg', '.txt')
            if label not in data.namelist():
                continue
            classes = {int(line.split()[0]) for line in data.read(label).splitlines() if line}
            if not classes or 0 in classes:
                continue
            image = Image.open(BytesIO(data.read(name))).convert('L')
            frame = np.asarray(image.resize((384, 256), Image.Resampling.BILINEAR))
            for x in (96, 192, 288):
                for y in (80, 128, 176):
                    for w in (48, 96):
                        yield frame, np.array([x, y, w, w], np.int32), None


def animals(archive: Path):
    """One centre probe per animal image. These images can also contain people."""
    with ZipFile(archive) as data:
        for name in sorted(data.namelist()):
            if not name.startswith('cats_and_dogs_filtered/') or not name.endswith('.jpg'):
                continue
            image = Image.open(BytesIO(data.read(name))).convert('L')
            frame = np.asarray(image.resize((384, 256), Image.Resampling.BILINEAR))
            yield frame, np.array([192, 128, 112, 112], np.int32), None
