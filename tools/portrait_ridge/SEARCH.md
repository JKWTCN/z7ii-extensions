# Independent People AF on the Z 7II

This page describes the [original ridge3 search and measurements](https://github.com/jackControls/z7ii-extensions/tree/45759779120e72bda708546c448f9f9bd83baeb8). The [ridge4 comparison](PAIRS.md) uses the same face search and evaluates a new eye selection rule. For the current search and measurements see [ridge6 acquisition and eye selection](ASYMMETRY.md).

**Photo Shooting Menu → Enhanced face detection → Prototype face + eyes** selects one subject from the active area. The optional ridge3 build adds this fifth choice. The [other four choices](README.md#choose-the-face-and-eye-sources) are still available. No physical camera tests have been performed.

**Use Enable for everyday shooting.** The independent path missed more faces and emitted fewer correct pairs than the project's neural detector in normal light. It made fewer wrong-eye proposals and worked better on the simulated mixed-light portraits below. This experiment cannot establish focus accuracy, latency or battery life on a body.

## What happens when an eye is missing

| Source | Face or head search | When eyes fail |
|---|---|---|
| Enable, one native face | Nikon supplies the face. Stage 2 can add missing eyes. | The native face and any native eye stay. |
| Enable, no native face | Stage 1 scores heads and faces at two scales. It prefers a sufficiently strong head. Stage 2 verifies and refines one candidate. | A verified box can have zero, one or two eyes. A rejected object supplies nothing. |
| Prototype eyes only | One Nikon face, with its native eye slots cleared. | Keep the face alone. |
| Prototype face + eyes | Search the luma image for a frontal face and track it. Ignore all native proposals on valid jobs. | Keep a verified face alone. No face means no proposal. |

The [two-stage model](../../extensions/plugins/people_af/people_twostage_infer.h) has no full-body fallback. Its [trainer](../people_twostage/prepare.py) reads CrowdHuman `hbox` annotations. The independent path also has no body detector or profile-specific model. It skips both neural stages and peer inference even on misses. Nikon still runs its native recognition before the extension hook and owns lens control. Invalid camera jobs are left alone.

## What runs in the worker

- [Face search](../../extensions/plugins/people_af/face_search.h) uses the [MIT-licensed Pico v6 facefinder](https://github.com/nenadmarkus/pico/tree/6ed0feb156a66965b0383fa0e1f5cf2573239567/core) by Nenad Markuš. Both the decision trees and the ridge coefficients are learned, non-neural models. Only the tree data is used from Pico. The evaluator implements the [integer format](https://github.com/nenadmarkus/pico/blob/6ed0feb156a66965b0383fa0e1f5cf2573239567/docs/architecture.md) inside the existing People AF worker.
- The worker scans ten window sizes from 144 down to 28 px, starting with larger faces. It caches offsets for the first eight trees, rejects windows early and keeps up to 12 peaks. A peak needs a margin of 3 Q12 units with nearby support or 5 alone. A margin of 7 stops the scan after that scale. Up to four nearby windows determine one crop. The cap of 65,536 tree evaluations applies across verification and search. Partial cascades never contribute scores. Busy scenes can exhaust the budget before the smallest scale finishes.
- **Local metering** precedes the first tree of each window, including verification. Nine samples cover the central third of the window. Discarding the lightest and darkest reduces sensitivity to individual highlights and shadows. For a mean below 34 or 68 on an 8-bit scale, signed thresholds shift by two or one bits, equivalent to comparing differences at 4× or 2× gain. Other windows use 1×. This preserves the original pixels for tracking and eyes. A sparse luma-span check skips nearly flat frames. Very dark faces can still fail the raw contrast guard.
- [Template matching](../../extensions/sdk/core/subject_af_match.h) moves an 8 × 8 patch by up to 12 luma pixels between worker samples. The template stays fixed. Every fourth interval the original winning window must pass the cascade at the translated position. Search restarts after 16 intervals, on a failed match or verification, or after a change to mode, focus, area, area bounds or a gap over 180 ms. During submission a separate patch can compensate for up to eight pixels of motion in Auto or Wide. Stale results expire. The 65 ms capture interval is unchanged.
- The [eye locator](../../extensions/plugins/people_af/ridge.h) runs again on each accepted face when the job requests eyes. Three crop widths (90%, 80%, 105%) share the same 784-byte table and workspace. The middle crop moves down 4% of face width. The best pair must pass the regular gate, or reach 82% of it with independent support from another crop at that level within 4.5% of face width for each eye. The bar marks only submitted prototype eyes. The face survives eye rejection.
- Only the main processor runs the new detector. The 468 trees occupy 209,664 bytes and the search state uses 2,348 bytes. No new frame buffer, heap allocation, floating-point path, companion protocol or task is needed. See the [module and stack budgets](README.md#compute-with-a-supplied-face-and-module-memory).

## Full-frame results

[Replay counts](results/search.json) compare the fixed-point C model at v0.45.0 with the independent path. Neither receives a face box. All stills start without tracking state. Each path returns at most one box. The reference uses the project's brightness correction, raw patch check and joint head/face selection. This is local worker inference. It excludes native AF, the peer handoff, live job timing and lens movement.

All 3,226 WIDER FACE validation images were resized to fit 384 × 256 with Pillow BOX filtering and edge padding. A hit requires at least 0.50 intersection over union with an eligible labelled face. The first two rows use the 3,000 frames with a valid face at least 8 × 8 px. The head-preferring neural model can return a real head that overlaps a face label poorly. Unmatched boxes therefore include localization differences. These counts measure one proposal per image, not official WIDER AP.

| WIDER FACE | Eligible frames | Neural hits | Prototype hits |
|---|---:|---:|---:|
| Original | 3,000 | 1,242 | 954 |
| Quarter luma | 3,000 | 1,158 | 834 |
| Original with a face 24–128 px wide, scored against those faces | 1,561 | 860 | 738 |
| Shaded face in a brighter scene | 144 | 21 | 11 |

There were 617 and 27 unmatched proposals respectively on the original 3,000 images. The prototype reached the work limit on 1,269 of all 3,226 scans. Shaded labels are 24–128 px wide, at least 8 px tall, with central-third mean below 68 and frame mean at least 68. They may be one of several faces. [A control](results/global_meter.json) using a single frame-wide brightness estimate also hit 11. The real-scene subset shows no measured improvement from local metering.

WIDER box labels cannot assess eyes. We shifted each of the [3,466 CUHK test portraits](README.md#offline-comparison-with-a-supplied-face) by up to 96 px horizontally and 40 px vertically with edge padding. Each correct eye must be within 20% of the labelled inter-eye distance. A wrong frame contains at least one proposed eye outside that tolerance. Rejections count toward the denominator. The same images generated all four rows.

| CUHK input | Correct pair, neural | Correct pair, independent | Wrong-eye frames, neural | Wrong-eye frames, independent |
|---|---:|---:|---:|---:|
| Original | 2,681 | 2,212 | 323 | 50 |
| Quarter luma | 2,310 | 1,717 | 302 | 28 |
| Quarter-luma subject, bright background | 876 | 1,339 | 87 | 22 |
| Original subject, dark background | 1,134 | 2,322 | 223 | 48 |

On originals, the prototype submitted 2,262 pairs, 823 face-only boxes and 381 misses. The neural path can also supply one eye. For mixed light, the label locates the relit region only. Its edge fades between 1.3 and 1.95 times the original box size. The background is either 160 plus one third of the image or one sixteenth of the image. The previous frame-wide meter produced 262 correct pairs and five wrong-eye frames on shaded subjects, and 2,170 correct pairs and 47 wrong-eye frames on dark backgrounds. These simulated contrasts omit noise, defocus and optical flare. The local gain change followed inspection of the quarter-luma results. These are development comparisons, with no guarantee of generalization.

**Motion and controls.** From the 2,354 initial CUHK matches at IoU ≥ 0.50, translate each image by (3, 2) pixels eight times, then reverse the movement. Of 37,664 subsequent frames, 28,248 reused the patch, 7,053 passed local verification and 2,363 rescanned. There were 37,663 box matches. This conditional test measures translation on repeated stills. It excludes initial failures, rotation, true motion blur and subject changes. On 65 COCO128 images without person labels the neural and independent paths proposed two and zero boxes. On 3,000 pet images they proposed 135 and 37. Some pet images include people.

## Processor checks

[Strict Cortex-A9 Thumb emulation](results/search_arm.json) exercised the actual worker with a stub clock and a trap on neural peer calls. Selected probes used 1.51 million instructions to acquire a face, 0.68 million per translated frame, 0.78 million for local verification and 10.05 million on one background. The largest of 18 cases used 10.59 million instructions. The maximum stack touched was 652 bytes. These are individual probes, not a timing distribution or a worst-case bound. The [trainer's reference](https://github.com/JKWTCN/z7ii-extensions/pull/49) counted 13.04 million on an A7 for full detection with refinement. Different processors, inputs and job paths prevent a direct power comparison.

In `[people_af]` expect `model=cascade_ridge`. After pending work drains, `head_runs` and `eye_runs` should stay flat. Review changes in `scan_runs`, `scan_tracks`, `scan_verified`, `scan_limits`, `scan_total_ms` and `scan_max_ms`. Scan timing excludes successful track-only frames and local verification. Check both displays, moving subjects, bright windows, silhouettes, occlusion, glasses, profiles, multiple people, false locks and recovery before considering a default change. Measure power on the body using the [A/B plan](README.md#camera-ab-plan).

## Data needed

The repository already includes neural inference weights. Replaying them requires validation data only. Compressed sizes are approximate.

| Source | Validation | Training |
|---|---|---|
| [WIDER FACE](https://huggingface.co/datasets/CUHK-CSE/wider_face/tree/main/data) | 363 MB images and 3.59 MB split | 1.47 GB images plus separate RetinaFace landmark annotations |
| [CrowdHuman](https://huggingface.co/datasets/sshao0516/CrowdHuman/tree/main) | 2.49 GB images and 23 MB annotations | 8.37 GB images and 80 MB annotations |
| [COCO 2017](https://github.com/cocodataset/cocodataset.github.io/blob/master/dataset/download.htm) | 1 GB images, 241 MB shared train/val annotations for keypoints | 18 GB images |

The three validation downloads amount to about 4.1 GB. The replay here used WIDER validation and the existing CUHK and control archives. COCO validation keypoints would add real scenes with one or two visible eyes. CrowdHuman would assess head coverage including back views. The [training recipe](../people_twostage/README.md) requires WIDER, RetinaFace labels, CrowdHuman and at least one negative source. With COCO training images the train/val preparation inputs total about 31 GB before landmark labels, extraction and generated arrays. Alternative negative archives include [CUB](https://data.caltech.edu/records/65de6-vp158) at 1.2 GB, [FGVC-Aircraft](https://www.robots.ox.ac.uk/~vgg/data/fgvc-aircraft/) at 2.75 GB and [Stanford Cars](https://www.tensorflow.org/datasets/catalog/cars196) at 1.82 GiB.

## Reproduction

Use the [environment, control checkout and fitted table](README.md#reproduce-from-the-repository-root). Keep the files local. Place the pinned [Pico model](https://github.com/nenadmarkus/pico/blob/6ed0feb156a66965b0383fa0e1f5cf2573239567/core/facefinder) at `$d/facefinder` and the two WIDER archives under `$d`. The builder validates the model digest before packing. Retain the [Pico MIT notice](https://github.com/nenadmarkus/pico/blob/6ed0feb156a66965b0383fa0e1f5cf2573239567/LICENSE) with any local package containing the model. The CUHK research terms still apply.

| File | SHA-256 |
|---|---|
| `facefinder` | `280b47a50201ab7c62d7efd4203d69d36e4a62c108bf8b702b11a7e8e2f2fae1` |
| `WIDER_val.zip` | `f9efbd09f28c5d2d884be8c0eaef3967158c866a593fc36ab0413e4b2a58a17a` |
| `wider_face_split.zip` | `c7561e4f5e7a118c249e0a5c5c902b0de90bbf120d7da9fa28d99041f68a8a5c` |

```sh
python -B "$t/search_replay.py" "$r/upstream/extensions" "$r/model" "$d/facefinder" \
  "$d/train.zip" "$d/WIDER_val.zip" "$d/wider_face_split.zip" \
  --coco "$d/coco128.zip" --animals "$d/animals.zip" > "$r/search.json"
python -B "$t/search_arm.py" "$r/upstream/extensions" "$r/model" "$d/facefinder" \
  "$d/train.zip" "$d/coco128.zip" > "$r/search_arm.json"
python -B - "$d/facefinder" "$r/face_cascade.h" <<'PY'
from pathlib import Path
from extensions.tools.people_cascade import write_header
import sys
write_header(Path(sys.argv[1]), Path(sys.argv[2]))
PY
clang -std=c11 -O1 -g -Wall -Wextra -Werror -Wno-unused-function \
  -fsanitize=address,undefined -fno-sanitize-recover=all -DTEST_SEARCH \
  -Iextensions/sdk/core -Iextensions/plugins/people_af -I"$r" "$t/check.c" -o "$r/check-search"
"$r/check-search"
```

For the previous frame-wide control replace per-window metering with the mean of samples at (8 + 16i, 8 + 16j) across the full frame, using the same 34 and 68 thresholds. For a five-choice camera build, use a fresh trial directory in the [card build recipe](README.md#reproduce-from-the-repository-root), change the local suffix from `ridge2` to `ridge3` and run the following trial command in place of the four-choice one.

```sh
build_card "$r/trial" --people-ridge-weights "$r/model/ridge_weights.h" \
  --people-face-cascade "$d/facefinder"
```
